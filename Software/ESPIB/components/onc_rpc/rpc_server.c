#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/param.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "onc_rpc.h"
#include "rpc_record.h"
#include "rpc_server.h"

#define MAX_ENDPOINTS     4
#define STACK_SIZE        4096
/*
 * Order is important: busy clients must not keep the net task from accepting
 * connections and handling aborts.
 */
#define NET_TASK_PRIO     8
#define WORKER_PRIO       7
#define SLOT_WAIT_MS      50        /* for a worker that is just closing its connection */
#define TASK_CORE         0         /* core 1 belongs to the GPIB task */

#define TRANSFER_TIMEOUT_US  (10 * 1000 * 1000)  /* complete one record or reply */
#define NET_TICK_US          (1000 * 1000)       /* timeout check in the net task */
#define NO_DEADLINE          INT64_MAX

/* Messages handled in the net task: call header with maximum auth plus a few integers */
#define NET_RX_SIZE       1024
#define NET_TX_SIZE       256

typedef struct {
    atomic_int            fd;       /* -1 = slot is free */
    const rpc_endpoint_t *ep;
    rpc_record_t          rec;
    int64_t               deadline; /* for the current record or the next one */
    uint8_t              *tx;
    size_t                tx_size;
} conn_t;

typedef struct {
    conn_t       conn;
    TaskHandle_t task;
    StaticTask_t tcb;
    StackType_t  stack[STACK_SIZE];
    uint8_t      rx[CONFIG_ONC_RPC_RECORD_SIZE];
    uint8_t      tx[RPC_RECORD_HDR_LEN + CONFIG_ONC_RPC_RECORD_SIZE];
} worker_t;

typedef struct {
    conn_t  conn;
    uint8_t rx[NET_RX_SIZE];
    uint8_t tx[NET_TX_SIZE];
} net_conn_t;

static const char *TAG = "rpc_server";

static const rpc_endpoint_t *endpoints;
static size_t       n_endpoints;
static int          listeners[MAX_ENDPOINTS];
static uint8_t      udp_rx[NET_RX_SIZE];
static uint8_t      udp_tx[NET_TX_SIZE];
static worker_t     workers[CONFIG_ONC_RPC_MAX_WORKERS];
static net_conn_t   net_conns[CONFIG_ONC_RPC_MAX_NET_CONNECTIONS];
static StaticTask_t net_tcb;
static StackType_t  net_stack[STACK_SIZE];

static bool would_block(void)
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

/* Waits until fd is readable or writable, false on timeout or error. */
static bool wait_fd(int fd, bool for_write, int64_t deadline)
{
    fd_set set;
    struct timeval tv, *timeout = NULL;

    if (deadline != NO_DEADLINE) {
        int64_t left = deadline - esp_timer_get_time();
        if (left <= 0) {
            return false;
        }
        tv.tv_sec = left / 1000000;
        tv.tv_usec = left % 1000000;
        timeout = &tv;
    }
    FD_ZERO(&set);
    FD_SET(fd, &set);
    return select(fd + 1, for_write ? NULL : &set, for_write ? &set : NULL, NULL, timeout) > 0;
}

/* --------------------------------------------------------------- connection */

static void conn_init(conn_t *c, uint8_t *rx, size_t rx_size, uint8_t *tx, size_t tx_size)
{
    c->tx = tx;
    c->tx_size = tx_size;
    rpc_record_init(&c->rec, rx, rx_size);
    atomic_init(&c->fd, -1);
}

/* Prepares for the next record. */
static void conn_idle(conn_t *c)
{
    rpc_record_reset(&c->rec);
    c->deadline = c->ep->idle_timeout_s == 0 ? NO_DEADLINE :
                  esp_timer_get_time() + c->ep->idle_timeout_s * 1000000LL;
}

static void conn_open(conn_t *c, int fd, const rpc_endpoint_t *ep)
{
    c->ep = ep;
    conn_idle(c);
    atomic_store(&c->fd, fd);       /* last: hands the slot over to its owner */
}

static void conn_close(conn_t *c)
{
    if (c->ep->on_close) {
        c->ep->on_close(c);
    }
    close(atomic_load(&c->fd));
    atomic_store(&c->fd, -1);       /* last: the slot can be reused from here on */
}

/* One non-blocking read. False if the connection has to be closed. */
static bool conn_read(conn_t *c)
{
    uint8_t *dst;
    size_t want = rpc_record_want(&c->rec, &dst);
    ssize_t n = recv(atomic_load(&c->fd), dst, want, MSG_DONTWAIT);

    if (n < 0) {
        return would_block();
    }
    if (n == 0) {
        return false;               /* closed by the client */
    }
    if (!rpc_record_partial(&c->rec)) {
        c->deadline = esp_timer_get_time() + TRANSFER_TIMEOUT_US;
    }
    if (rpc_record_advance(&c->rec, n) == RPC_RECORD_ERROR) {
        ESP_LOGW(TAG, "record exceeds limits, closing connection");
        return false;
    }
    return true;
}

static bool send_all(int fd, const uint8_t *buf, size_t len, int64_t deadline)
{
    while (len > 0) {
        ssize_t n = send(fd, buf, len, MSG_DONTWAIT);
        if (n >= 0) {
            buf += n;
            len -= n;
        } else if (!would_block() || !wait_fd(fd, true, deadline)) {
            return false;
        }
    }
    return true;
}

/*
 * Executes the received call and sends the reply, waiting at most send_wait_us
 * for a slow client. False if the connection has to be closed.
 */
static bool conn_execute(conn_t *c, int64_t send_wait_us)
{
    size_t len = rpc_dispatch(c->ep->services, c->ep->n_services, c,
                              c->rec.buf, c->rec.len,
                              c->tx + RPC_RECORD_HDR_LEN, c->tx_size - RPC_RECORD_HDR_LEN);
    if (len == 0) {
        ESP_LOGW(TAG, "invalid RPC message, closing connection");
        return false;
    }
    rpc_record_put_header(c->tx, len);
    conn_idle(c);
    return send_all(atomic_load(&c->fd), c->tx, RPC_RECORD_HDR_LEN + len,
                    esp_timer_get_time() + send_wait_us);
}

bool rpc_conn_lost(const void *conn)
{
    const conn_t *c = conn;
    uint8_t b;
    ssize_t n = recv(atomic_load(&c->fd), &b, 1, MSG_PEEK | MSG_DONTWAIT);

    return n == 0 || (n < 0 && !would_block());
}

/* ------------------------------------------------------------------ workers */

static void worker_task(void *arg)
{
    worker_t *w = arg;
    conn_t *c = &w->conn;

    for (;;) {
        /* Notifications are only a hint, the slot state decides */
        while (atomic_load(&c->fd) < 0) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        }

        int fd = atomic_load(&c->fd);
        bool ok = true;
        while (ok) {
            ok = wait_fd(fd, false, c->deadline) && conn_read(c);
            if (ok && c->rec.status == RPC_RECORD_READY) {
                ok = conn_execute(c, TRANSFER_TIMEOUT_US);
            }
        }
        conn_close(c);
        ESP_LOGI(TAG, "worker %d: closed, min. free stack %u, heap %u, min. heap %u",
                 (int)(w - workers), (unsigned)uxTaskGetStackHighWaterMark(NULL),
                 (unsigned)esp_get_free_heap_size(), (unsigned)esp_get_minimum_free_heap_size());
    }
}

/* ----------------------------------------------------------------- net task */

/* Detects clients that vanished without closing the connection, after about 25 s. */
static void set_options(int fd)
{
    const int on = 1, idle = 10, interval = 5, count = 3;

    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
}

static bool assign(int fd, const rpc_endpoint_t *ep)
{
    if (ep->transport == RPC_TCP_SHORT) {
        for (int i = 0; i < CONFIG_ONC_RPC_MAX_NET_CONNECTIONS; i++) {
            if (atomic_load(&net_conns[i].conn.fd) < 0) {
                conn_open(&net_conns[i].conn, fd, ep);
                return true;
            }
        }
    } else {
        for (int i = 0; i < CONFIG_ONC_RPC_MAX_WORKERS; i++) {
            if (atomic_load(&workers[i].conn.fd) < 0) {
                conn_open(&workers[i].conn, fd, ep);
                xTaskNotifyGive(workers[i].task);
                return true;
            }
        }
    }
    return false;
}

static void accept_client(int listener, const rpc_endpoint_t *ep)
{
    int fd = accept(listener, NULL, NULL);

    if (fd < 0) {
        if (!would_block() && errno != ECONNABORTED) {
            ESP_LOGE(TAG, "accept on port %u: errno %d", ep->port, errno);
            vTaskDelay(pdMS_TO_TICKS(100));     /* the listener stays readable */
        }
        return;
    }
    set_options(fd);
    for (int ms = 0; !assign(fd, ep); ms += 5) {
        if (ep->transport != RPC_TCP_WORKER || ms >= SLOT_WAIT_MS) {
            ESP_LOGW(TAG, "port %u: too many connections", ep->port);
            close(fd);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(5) + 1);
    }
}

static void serve_datagram(int fd, const rpc_endpoint_t *ep)
{
    struct sockaddr_in from;
    socklen_t from_len = sizeof(from);
    ssize_t n = recvfrom(fd, udp_rx, sizeof(udp_rx), MSG_DONTWAIT,
                         (struct sockaddr *)&from, &from_len);

    if (n <= 0) {
        return;
    }
    size_t len = rpc_dispatch(ep->services, ep->n_services, NULL,
                              udp_rx, n, udp_tx, sizeof(udp_tx));
    if (len > 0) {      /* a lost reply is up to the client, as with any UDP packet */
        sendto(fd, udp_tx, len, MSG_DONTWAIT, (struct sockaddr *)&from, from_len);
    }
}

static void net_task(void *arg)
{
    for (;;) {
        fd_set set;
        int max_fd = -1;
        struct timeval tv = { .tv_sec = NET_TICK_US / 1000000 };

        FD_ZERO(&set);
        for (size_t i = 0; i < n_endpoints; i++) {
            FD_SET(listeners[i], &set);
            max_fd = MAX(max_fd, listeners[i]);
        }
        for (int i = 0; i < CONFIG_ONC_RPC_MAX_NET_CONNECTIONS; i++) {
            int fd = atomic_load(&net_conns[i].conn.fd);
            if (fd >= 0) {
                FD_SET(fd, &set);
                max_fd = MAX(max_fd, fd);
            }
        }

        if (select(max_fd + 1, &set, NULL, NULL, &tv) < 0) {
            ESP_LOGE(TAG, "select: errno %d", errno);
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        /* Existing connections first: accept_client() may reuse a slot and its fd number */
        int64_t now = esp_timer_get_time();
        for (int i = 0; i < CONFIG_ONC_RPC_MAX_NET_CONNECTIONS; i++) {
            conn_t *c = &net_conns[i].conn;
            int fd = atomic_load(&c->fd);
            if (fd < 0) {
                continue;
            }
            bool ok = now < c->deadline;
            if (ok && FD_ISSET(fd, &set)) {
                ok = conn_read(c);
                if (ok && c->rec.status == RPC_RECORD_READY) {
                    ok = conn_execute(c, 0);
                }
            }
            if (!ok) {
                conn_close(c);
            }
        }
        for (size_t i = 0; i < n_endpoints; i++) {
            if (!FD_ISSET(listeners[i], &set)) {
                continue;
            }
            if (endpoints[i].transport == RPC_UDP_SHORT) {
                serve_datagram(listeners[i], &endpoints[i]);
            } else {
                accept_client(listeners[i], &endpoints[i]);
            }
        }
    }
}

static int open_listener(const rpc_endpoint_t *ep)
{
    const bool udp = ep->transport == RPC_UDP_SHORT;
    const int on = 1;
    const struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(ep->port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    int fd = udp ? socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP) :
                   socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (fd < 0) {
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    /*
     * A backlog above the accept mailbox size makes lwIP abort connections
     * instead of letting the client retry.
     * Non-blocking: the client may be gone again between select() and accept().
     */
    if (bind(fd, (const struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        (!udp && listen(fd, CONFIG_LWIP_TCP_ACCEPTMBOX_SIZE) != 0) ||
        fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

esp_err_t rpc_server_start(const rpc_endpoint_t *eps, size_t n)
{
    if (endpoints) {
        return ESP_ERR_INVALID_STATE;
    }
    if (n == 0 || n > MAX_ENDPOINTS) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < n; i++) {
        listeners[i] = open_listener(&eps[i]);
        if (listeners[i] < 0) {
            ESP_LOGE(TAG, "cannot open port %u: errno %d", eps[i].port, errno);
            while (i-- > 0) {
                close(listeners[i]);
            }
            return ESP_FAIL;
        }
    }
    endpoints = eps;
    n_endpoints = n;

    for (int i = 0; i < CONFIG_ONC_RPC_MAX_NET_CONNECTIONS; i++) {
        net_conn_t *nc = &net_conns[i];
        conn_init(&nc->conn, nc->rx, sizeof(nc->rx), nc->tx, sizeof(nc->tx));
    }
    for (int i = 0; i < CONFIG_ONC_RPC_MAX_WORKERS; i++) {
        worker_t *w = &workers[i];
        conn_init(&w->conn, w->rx, sizeof(w->rx), w->tx, sizeof(w->tx));
        w->task = xTaskCreateStaticPinnedToCore(worker_task, "rpc_worker", STACK_SIZE, w,
                                                WORKER_PRIO, w->stack, &w->tcb, TASK_CORE);
    }
    xTaskCreateStaticPinnedToCore(net_task, "rpc_net", STACK_SIZE, NULL,
                                  NET_TASK_PRIO, net_stack, &net_tcb, TASK_CORE);
    return ESP_OK;
}

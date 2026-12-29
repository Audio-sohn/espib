#include <errno.h>
#include <fcntl.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "lwip/sockets.h"
#include "gpib.h"
#include "sdkconfig.h"
#include "vxi11_intr.h"
#include "vxi11_link.h"

#define INTR_PROG           395185
#define INTR_VERS           1
#define DEVICE_INTR_SRQ     30
#define FAMILY_TCP          0

#define CONNECT_TIMEOUT_S   3
#define HDR_WORDS           12      /* record header, RPC call header, handle length */

#define TASK_PRIO           9       /* sends must not wait for busy clients */
#define TASK_CORE           0       /* on core 1, the GPIB task would delay it */
#define STACK_SIZE          4096

typedef struct {
    const void *conn;               /* core connection, NULL = free */
    int         fd;
} channel_t;

static const char *TAG = "vxi11_intr";

static channel_t         channels[CONFIG_ONC_RPC_MAX_WORKERS];
static TaskHandle_t      srq_task;
static StaticTask_t      task_buf;
static StackType_t       stack[STACK_SIZE];
static SemaphoreHandle_t mutex;     /* channels; never held while waiting for a client */
static StaticSemaphore_t mutex_buf;

static void enter(void) { xSemaphoreTake(mutex, portMAX_DELAY); }
static void leave(void) { xSemaphoreGive(mutex); }

/* ---------------------------------------------- channels, call with mutex held */

static channel_t *find(const void *conn)
{
    for (int i = 0; i < CONFIG_ONC_RPC_MAX_WORKERS; i++) {
        if (channels[i].conn == conn) {
            return &channels[i];
        }
    }
    return NULL;
}

static void close_channel(channel_t *c)
{
    close(c->fd);
    c->conn = NULL;
}

/*
 * Some clients answer the messages. Discards that, or they would block at some
 * point. False if the client has closed the channel.
 */
static bool drain(int fd)
{
    uint8_t buf[64];

    for (int i = 0; i < 100; i++) {
        ssize_t n = recv(fd, buf, sizeof(buf), MSG_DONTWAIT);
        if (n <= 0) {
            return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
        }
    }
    return false;       /* sends without end */
}

/* ----------------------------------------------------------------- messages */

static void send_srq(const void *conn, const uint8_t *handle, size_t handle_len)
{
    static uint32_t xid;
    uint8_t buf[HDR_WORDS * 4 + VXI11_MAX_SRQ_HANDLE];
    size_t len = HDR_WORDS * 4 + ((handle_len + 3) & ~(size_t)3);
    xdr_writer_t w;

    xdr_writer_init(&w, buf, sizeof(buf));
    xdr_write_u32(&w, 0x80000000u | (uint32_t)(len - 4));   /* last fragment */
    xdr_write_u32(&w, ++xid);
    xdr_write_u32(&w, 0);           /* call */
    xdr_write_u32(&w, 2);           /* RPC version */
    xdr_write_u32(&w, INTR_PROG);
    xdr_write_u32(&w, INTR_VERS);
    xdr_write_u32(&w, DEVICE_INTR_SRQ);
    for (int i = 0; i < 4; i++) {
        xdr_write_u32(&w, 0);       /* no credentials, no verifier */
    }
    xdr_write_opaque(&w, handle, handle_len);

    enter();
    channel_t *c = find(conn);
    if (c && (!drain(c->fd) || send(c->fd, buf, w.pos, MSG_DONTWAIT) != (ssize_t)w.pos)) {
        ESP_LOGW(TAG, "client does not receive interrupts, closing the channel");
        close_channel(c);
    }
    leave();
}

static void run(void *arg)
{
    for (;;) {
        const void *conn;
        uint8_t handle[VXI11_MAX_SRQ_HANDLE];
        size_t len;

        if (gpib_srq_wait()) {
            vxi11_link_srq();
        }
        while (vxi11_link_take_srq(&conn, handle, &len)) {
            send_srq(conn, handle, len);
        }
    }
}

/* --------------------------------------------------------------- procedures */

static int connect_to(uint32_t addr, uint16_t port)
{
    const int on = 1;
    const struct sockaddr_in to = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = htonl(addr),
    };
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (fd < 0) {
        return -1;
    }
    bool ok = fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
    if (ok && connect(fd, (const struct sockaddr *)&to, sizeof(to)) != 0) {
        struct timeval timeout = { .tv_sec = CONNECT_TIMEOUT_S };
        int err = 0;
        socklen_t len = sizeof(err);
        fd_set set;

        ok = errno == EINPROGRESS;
        FD_ZERO(&set);
        FD_SET(fd, &set);
        ok = ok && select(fd + 1, NULL, &set, NULL, &timeout) > 0 &&
             getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err == 0;
    }
    if (!ok) {
        close(fd);
        return -1;
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    return fd;
}

vxi11_error_t vxi11_intr_create(const void *conn, const vxi11_remote_func_t *client)
{
    if (client->family != FAMILY_TCP || client->prog != INTR_PROG || client->vers != INTR_VERS) {
        return VXI11_ERR_NOT_SUPPORTED;
    }
    enter();
    channel_t *c = find(conn);
    if (c && !drain(c->fd)) {
        close_channel(c);           /* closed by the client without destroy_intr_chan */
        c = NULL;
    }
    leave();
    if (c) {
        return VXI11_ERR_CHANNEL_EXISTS;
    }

    int fd = connect_to(client->host_addr, client->host_port);
    if (fd < 0) {
        return VXI11_ERR_NO_CHANNEL;
    }
    enter();
    c = find(NULL);                 /* there is one for every connection */
    c->fd = fd;
    c->conn = conn;
    leave();
    return VXI11_OK;
}

vxi11_error_t vxi11_intr_destroy(const void *conn)
{
    enter();
    channel_t *c = find(conn);
    if (c) {
        close_channel(c);
    }
    leave();
    return c ? VXI11_OK : VXI11_ERR_NO_CHANNEL;
}

vxi11_error_t vxi11_intr_enable_srq(const void *conn, const vxi11_enable_srq_t *p)
{
    /* SRQ may be asserted already: the link gets a message for that, too */
    vxi11_error_t err = vxi11_link_enable_srq(conn, p, gpib_srq());

    xTaskNotifyGive(srq_task);
    return err;
}

void vxi11_intr_init(void)
{
    mutex = xSemaphoreCreateMutexStatic(&mutex_buf);
    srq_task = xTaskCreateStaticPinnedToCore(run, "srq", STACK_SIZE, NULL, TASK_PRIO,
                                             stack, &task_buf, TASK_CORE);
}

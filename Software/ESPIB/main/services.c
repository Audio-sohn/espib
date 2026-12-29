#include "portmapper.h"
#include "rpc_server.h"
#include "services.h"
#include "vxi11.h"

/* Any free ports: clients ask the port mapper and create_link */
#define CORE_PORT   5000
#define ABORT_PORT  5001

static const rpc_endpoint_t endpoints[] = {
    { .transport = RPC_TCP_WORKER, .port = CORE_PORT, .services = &vxi11_core_service,
      .n_services = 1, .on_close = vxi11_core_closed },
    { .transport = RPC_TCP_SHORT, .port = ABORT_PORT, .services = &vxi11_abort_service,
      .n_services = 1 },
    { .transport = RPC_TCP_SHORT, .port = PORTMAPPER_PORT, .idle_timeout_s = 10,
      .services = &portmapper_service, .n_services = 1 },
    { .transport = RPC_UDP_SHORT, .port = PORTMAPPER_PORT,
      .services = &portmapper_service, .n_services = 1 },
};

static const portmapper_entry_t mappings[] = {
    { VXI11_CORE_PROG, VXI11_CORE_VERS, PORTMAPPER_PROTO_TCP, CORE_PORT },
};

esp_err_t services_start(void)
{
    vxi11_init(ABORT_PORT);
    portmapper_init(mappings, sizeof(mappings) / sizeof(mappings[0]));
    return rpc_server_start(endpoints, sizeof(endpoints) / sizeof(endpoints[0]));
}

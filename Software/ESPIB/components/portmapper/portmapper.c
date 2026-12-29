#include "portmapper.h"

#define PMAP_PROG         100000
#define PMAP_VERS         2
#define PMAPPROC_GETPORT  3

static const portmapper_entry_t *table;
static size_t table_len;

/* unsigned getport(prog, vers, proto, port), port is ignored; 0 = not available */
static rpc_accept_stat_t getport(void *conn, xdr_reader_t *args, xdr_writer_t *results)
{
    uint32_t prog  = xdr_read_u32(args);
    uint32_t vers  = xdr_read_u32(args);
    uint32_t proto = xdr_read_u32(args);
    uint32_t port  = 0;

    xdr_read_u32(args);
    if (args->error) {
        return RPC_GARBAGE_ARGS;
    }
    for (size_t i = 0; i < table_len; i++) {
        if (table[i].prog == prog && table[i].vers == vers && table[i].proto == proto) {
            port = table[i].port;
            break;
        }
    }
    xdr_write_u32(results, port);
    return RPC_SUCCESS;
}

static const rpc_proc_t procs[] = { { PMAPPROC_GETPORT, getport } };

const rpc_service_t portmapper_service = { PMAP_PROG, PMAP_VERS, procs, 1 };

void portmapper_init(const portmapper_entry_t *entries, size_t n)
{
    table = entries;
    table_len = n;
}

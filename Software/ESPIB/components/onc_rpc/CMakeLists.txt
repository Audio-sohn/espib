idf_component_register(SRCS "rpc_xdr.c" "rpc_message.c" "rpc_dispatch.c" "rpc_record.c"
                            "rpc_server.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "private_include"
                       PRIV_REQUIRES lwip esp_timer)

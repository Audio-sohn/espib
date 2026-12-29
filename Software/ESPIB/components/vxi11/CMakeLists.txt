idf_component_register(SRCS "vxi11_core.c" "vxi11_xdr.c" "vxi11_link.c" "vxi11_intr.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "private_include"
                       REQUIRES onc_rpc
                       PRIV_REQUIRES gpib esp_timer lwip)

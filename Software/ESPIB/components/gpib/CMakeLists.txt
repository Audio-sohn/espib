if(CONFIG_GPIB_UART_BACKEND)
    set(srcs "gpib_uart.c")
else()
    set(srcs "gpib_protocol.c" "gpib_handshake.c" "gpib_hal.c")
endif()

idf_component_register(SRCS "gpib.c" "gpib_lock.c" ${srcs}
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "private_include"
                       PRIV_REQUIRES esp_driver_gpio esp_driver_uart esp_timer)

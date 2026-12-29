if(CONFIG_TERMINAL_UART)
    set(port "port_uart.c")
else()
    set(port "port_usb.c")
endif()

idf_component_register(SRCS "terminal.c" ${port}
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "private_include"
                       PRIV_REQUIRES gpib esp_app_format esp_driver_uart esp_driver_usb_serial_jtag
                                     esp_hal_usb esp_timer)

idf_component_register(SRCS "usb_rcp_transport.c" INCLUDE_DIRS "."
    PRIV_REQUIRES esp_timer esp_system openthread espressif__usb espressif__usb_host_cdc_acm)

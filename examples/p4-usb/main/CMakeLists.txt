idf_component_register(SRCS "probe.c" PRIV_REQUIRES usb)
target_include_directories(${COMPONENT_LIB} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../..")

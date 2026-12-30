set(REQ esp_netif esp_event esp_wifi nvs_flash freertos minihub_provision esp_eth minihub_adapter minihub_core)
set(SRCS "minihub_net.c" "minihub_net_cfg.c")
if(CONFIG_MINIHUB_NET_WIFI_STA)
    list(APPEND SRCS "wifi_adapter.c")
endif()

idf_component_register(
    SRCS ${SRCS}
    INCLUDE_DIRS "include"
    REQUIRES ${REQ}
)

# lwIP defaults to DNS_TABLE_SIZE=4 (also caps DNS_MAX_REQUESTS and
# DNS_MAX_SOURCE_PORTS). Boot launches 6+ cloud clients concurrently; on a slow
# WAN 4 pending queries saturate the table and dns_enqueue() returns ERR_MEM,
# which netdb.c maps to EAI_FAIL(202) for every subsequent hostname. 32 slots
# cost ~9 KB static BSS and absorb normal boot bursts.
# DNS_MAX_RETRIES defaults to 4 x DNS_TMR_INTERVAL(1000ms) = 4 s per DNS server,
# 8 s across main + fallback. getaddrinfo() waits that whole time synchronously
# inside the caller's task; 2 retries cap a failed lookup at ~4 s total while
# DNS_TABLE_SIZE=32 still absorbs concurrent boot bursts.
idf_component_get_property(_lwip_lib lwip COMPONENT_LIB)
if(_lwip_lib AND TARGET ${_lwip_lib})
    target_compile_definitions(${_lwip_lib} PRIVATE DNS_TABLE_SIZE=32 DNS_MAX_RETRIES=2)
    # lwIP default is 8 in-flight tcpip input messages. Boot and IM/LLM TLS
    # bursts enqueue more RX packets than that; 32 matches DNS_TABLE_SIZE and
    # has no Kconfig knob.
    target_compile_definitions(${_lwip_lib} PRIVATE MEMP_NUM_TCPIP_MSG_INPKT=32)
endif()

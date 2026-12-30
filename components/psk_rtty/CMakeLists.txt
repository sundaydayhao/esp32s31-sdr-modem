set(srcs "psk_rtty.c")
if(IDF_TARGET STREQUAL "esp32p4")
    list(APPEND srcs "psk_viterbi_p4.S")
endif()
idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include" "../../main"
)

target_compile_options(${COMPONENT_LIB} PRIVATE -O3)

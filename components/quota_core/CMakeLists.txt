idf_component_register(
    SRCS "quota_parse.c" "backoff.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES espressif__cjson
)

#pragma once

typedef enum {
    CERR_OK = 0,
    CERR_RFPARAM,
    CERR_MEMORY,
    CERR_FORMAT_FAILED,
    CERR_MOUNT_FAILED,
} cerr_t;

extern const char* cerr_to_str(cerr_t err);
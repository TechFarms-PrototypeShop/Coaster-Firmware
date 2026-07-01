#include "coaster_error.h"

const char* cerr_to_str(cerr_t err) {
    switch(err) {
        case CERR_OK:
            return "OK";
        case CERR_RFPARAM:
            return "RFPARAM";
        case CERR_MEMORY:
            return "OUT OF MEMORY";
        case CERR_FORMAT_FAILED:
            return "FORMAT FAILED";
        case CERR_MOUNT_FAILED:
            return "MOUNT FAILED";
        default:
            return "UNKNOWN";
    }
}
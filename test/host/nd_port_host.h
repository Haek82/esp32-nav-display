/**
 * @file nd_port_host.h
 * @brief Host-side test control for the nd_port.h implementation.
 */
#pragma once

#include "nd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Sets the value that nd_now_ms() returns on the host. */
void nd_port_host_set_now(nd_time_ms_t now);

#ifdef __cplusplus
}
#endif

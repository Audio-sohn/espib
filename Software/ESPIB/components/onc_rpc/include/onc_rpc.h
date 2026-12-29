/*
 * ONC RPC v2 server library: common limits.
 *
 * The library knows nothing about concrete services, hardware or VXI-11.
 */
#pragma once

#include "sdkconfig.h"

#define ONC_RPC_VERSION       2
#define ONC_RPC_MAX_AUTH_LEN  400   /* RFC 5531, section 8.2 */

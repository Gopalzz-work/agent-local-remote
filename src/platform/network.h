#ifndef ALR_PLATFORM_NETWORK_H
#define ALR_PLATFORM_NETWORK_H

/* The check for the local network. All addresses are IPv6 addresses with the highest byte first. An IPv4
 * address has the form ::ffff:a.b.c.d, so its network prefix has 96 more bits. */

#include <stdbool.h>
#include <stdint.h>

#include "platform/io.h"

/* True if <address> is in one of the networks that this PC is connected to directly, or if it is this PC.
 * After an error of the system the answer is false. */
bool alr_network_local(const uint8_t address[ALR_IO_ADDRESS_BYTES]);

/* The parts that are the same on each system. */

bool alr_network_loopback(const uint8_t address[ALR_IO_ADDRESS_BYTES]);
/* <own> is an address of this PC, and <prefix> is the size of its network prefix in bits. */
bool alr_network_contains(const uint8_t own[ALR_IO_ADDRESS_BYTES], uint32_t prefix,
                          const uint8_t address[ALR_IO_ADDRESS_BYTES]);
void alr_network_from_ip4(const uint8_t ip4[4], uint8_t address[ALR_IO_ADDRESS_BYTES]);

#endif

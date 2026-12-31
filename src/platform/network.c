#include "platform/network.h"

#include <string.h>

#include "common/bytes.h"

/* A larger network is not a local one. It is a wrong setting or a tunnel for all addresses. */
enum { IP4_BITS = 96, MIN_IP4_PREFIX = 8, MIN_IP6_PREFIX = 32, IP4_START = 12, BYTE_BITS = 8 };

static const uint8_t ip4_start[IP4_START] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};

static bool is_ip4(const uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    return memcmp(address, ip4_start, IP4_START) == 0;
}

void alr_network_from_ip4(const uint8_t ip4[4], uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    alr_copy(address, ip4_start, IP4_START);
    alr_copy(address + IP4_START, ip4, 4);
}

bool alr_network_loopback(const uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    static const uint8_t ip6_loopback[ALR_IO_ADDRESS_BYTES] = {[ALR_IO_ADDRESS_BYTES - 1] = 1};
    return memcmp(address, ip6_loopback, sizeof ip6_loopback) == 0 ||
           (is_ip4(address) && address[IP4_START] == 127);
}

bool alr_network_contains(const uint8_t own[ALR_IO_ADDRESS_BYTES], uint32_t prefix,
                          const uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    const uint32_t minimum = is_ip4(own) ? IP4_BITS + MIN_IP4_PREFIX : MIN_IP6_PREFIX;
    if (prefix < minimum || prefix > ALR_IO_ADDRESS_BYTES * BYTE_BITS) {
        return false;
    }
    const uint32_t bytes = prefix / BYTE_BITS;
    const uint32_t bits = prefix % BYTE_BITS;
    if (memcmp(own, address, bytes) != 0) {
        return false;
    }
    if (bits == 0) {
        return true;
    }
    const uint32_t different = (uint32_t)own[bytes] ^ (uint32_t)address[bytes];
    return different >> (BYTE_BITS - bits) == 0;
}

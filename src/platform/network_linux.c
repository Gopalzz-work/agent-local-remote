#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <stddef.h>
#include <sys/socket.h>

#include "common/bytes.h"
#include "platform/network.h"

enum { IP4_BITS = 96, BYTE_BITS = 8 };

/* The number of bits in the network mask. */
static uint32_t mask_bits(const uint8_t *mask, size_t size)
{
    uint32_t bits = 0;
    while (bits < size * BYTE_BITS &&
           (((uint32_t)mask[bits / BYTE_BITS] >> (BYTE_BITS - 1U - (bits % BYTE_BITS))) & 1U) != 0) {
        bits++;
    }
    return bits;
}

static bool in_network(const struct ifaddrs *entry, const uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    if (entry->ifa_addr == NULL || entry->ifa_netmask == NULL || (entry->ifa_flags & (unsigned int)IFF_UP) == 0) {
        return false;
    }
    if (entry->ifa_addr->sa_family == AF_INET) {
        struct sockaddr_in own;
        struct sockaddr_in mask;
        uint8_t ip6[ALR_IO_ADDRESS_BYTES];
        alr_copy(&own, entry->ifa_addr, sizeof own);
        alr_copy(&mask, entry->ifa_netmask, sizeof mask);
        alr_network_from_ip4((const uint8_t *)&own.sin_addr, ip6);
        return alr_network_contains(
            ip6, IP4_BITS + mask_bits((const uint8_t *)&mask.sin_addr, sizeof mask.sin_addr), address);
    }
    if (entry->ifa_addr->sa_family == AF_INET6) {
        struct sockaddr_in6 own;
        struct sockaddr_in6 mask;
        alr_copy(&own, entry->ifa_addr, sizeof own);
        alr_copy(&mask, entry->ifa_netmask, sizeof mask);
        return alr_network_contains(own.sin6_addr.s6_addr,
                                    mask_bits(mask.sin6_addr.s6_addr, sizeof mask.sin6_addr), address);
    }
    return false;
}

bool alr_network_local(const uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    struct ifaddrs *list = NULL;
    if (alr_network_loopback(address)) {
        return true;
    }
    if (getifaddrs(&list) != 0) {
        return false;
    }
    bool local = false;
    for (const struct ifaddrs *entry = list; entry != NULL && !local; entry = entry->ifa_next) {
        local = in_network(entry, address);
    }
    freeifaddrs(list);
    return local;
}

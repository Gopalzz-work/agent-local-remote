#include "platform/network.h"

#include "common/bytes.h"
#include "platform/windows_common.h"

#include <iphlpapi.h>
#include <ws2tcpip.h>

/* Each adapter needs some KB. With more adapters than fit here, nobody has access. */
enum { LIST_BYTES = 256 * 1024, IP4_BITS = 96 };

static bool in_network(const IP_ADAPTER_UNICAST_ADDRESS_LH *entry, const uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    const SOCKADDR *own = entry->Address.lpSockaddr;
    if (own->sa_family == AF_INET) {
        struct sockaddr_in ip4;
        uint8_t ip6[ALR_IO_ADDRESS_BYTES];
        alr_copy(&ip4, own, sizeof ip4);
        alr_network_from_ip4((const uint8_t *)&ip4.sin_addr, ip6);
        return alr_network_contains(ip6, IP4_BITS + (uint32_t)entry->OnLinkPrefixLength, address);
    }
    if (own->sa_family == AF_INET6) {
        struct sockaddr_in6 ip6;
        alr_copy(&ip6, own, sizeof ip6);
        return alr_network_contains(ip6.sin6_addr.s6_addr, entry->OnLinkPrefixLength, address);
    }
    return false;
}

bool alr_network_local(const uint8_t address[ALR_IO_ADDRESS_BYTES])
{
    static union {
        IP_ADAPTER_ADDRESSES_LH first;
        uint8_t bytes[LIST_BYTES];
    } list;
    ULONG size = sizeof list;
    if (alr_network_loopback(address)) {
        return true;
    }
    const ULONG flags =
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME;
    if (GetAdaptersAddresses(AF_UNSPEC, flags, NULL, &list.first, &size) != NO_ERROR) {
        return false;
    }
    for (const IP_ADAPTER_ADDRESSES_LH *adapter = &list.first; adapter != NULL; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp) {
            continue;
        }
        for (const IP_ADAPTER_UNICAST_ADDRESS_LH *entry = adapter->FirstUnicastAddress; entry != NULL;
             entry = entry->Next) {
            if (in_network(entry, address)) {
                return true;
            }
        }
    }
    return false;
}

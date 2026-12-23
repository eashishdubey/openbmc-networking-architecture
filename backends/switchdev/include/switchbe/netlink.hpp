// SPDX-License-Identifier: Apache-2.0
//
// Minimal rtnetlink client: just enough to drive a VLAN-aware Linux bridge
// and bonding over switchdev-offloaded ports. No libnl dependency, so it
// builds in the OpenBMC SDK with no extra recipes.
#pragma once

#include "switchcore/error.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace switchbe::nl
{

/// Builds one netlink request in a contiguous, correctly aligned buffer.
class Message
{
  public:
    Message(uint16_t type, uint16_t flags);

    template <typename T>
    void putHeader(const T& header)
    {
        append(&header, sizeof(T));
    }
    void attr(uint16_t type, const void* data, size_t len);
    void attrU8(uint16_t type, uint8_t v)
    {
        attr(type, &v, sizeof(v));
    }
    void attrU16(uint16_t type, uint16_t v)
    {
        attr(type, &v, sizeof(v));
    }
    void attrU32(uint16_t type, uint32_t v)
    {
        attr(type, &v, sizeof(v));
    }
    void attrString(uint16_t type, const std::string& s);
    size_t beginNest(uint16_t type);
    void endNest(size_t offset);

    /// Finalises nlmsg_len and returns the bytes to send.
    const std::vector<uint8_t>& finish(uint32_t seq);

  private:
    void append(const void* data, size_t len);
    void align();
    std::vector<uint8_t> buf;
};

class Socket
{
  public:
    Socket();
    ~Socket();
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    /// Send a request with NLM_F_ACK and wait for the kernel's verdict.
    switchcore::Status transact(Message& msg);

  private:
    int fd = -1;
    uint32_t seq = 1;
};

// High-level operations used by the switchdev backend.
switchcore::Status setLinkUp(Socket& s, int ifindex, bool up);
switchcore::Status setMtu(Socket& s, int ifindex, uint32_t mtu);
switchcore::Status setMaster(Socket& s, int ifindex, int masterIfindex);
switchcore::Status createBridge(Socket& s, const std::string& name,
                                bool vlanFiltering);
switchcore::Status setBridgeStp(Socket& s, int bridgeIfindex, bool enabled);
/// bridge vlan add/del dev <ifindex> vid <start>[-<end>] [pvid] [untagged]
switchcore::Status bridgeVlan(Socket& s, int ifindex, uint16_t start,
                              uint16_t end, bool pvid, bool untagged, bool add,
                              bool self = false);
switchcore::Status createBond(Socket& s, const std::string& name, bool lacp,
                              bool fastRate, uint32_t minLinks);
switchcore::Status deleteLink(Socket& s, int ifindex);

} // namespace switchbe::nl

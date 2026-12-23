// SPDX-License-Identifier: Apache-2.0
#include "switchbe/netlink.hpp"

#include "switchcore/registry.hpp"

#include <linux/if_bridge.h>
#include <linux/if_link.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <sys/socket.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cstring>
#include <format>

namespace switchbe::nl
{

using switchcore::fail;
using switchcore::ok;
using switchcore::Status;
namespace msg = switchcore::msg;

Message::Message(uint16_t type, uint16_t flags)
{
    nlmsghdr h{};
    h.nlmsg_type = type;
    h.nlmsg_flags = static_cast<uint16_t>(flags | NLM_F_REQUEST | NLM_F_ACK);
    append(&h, sizeof(h));
}

void Message::append(const void* data, size_t len)
{
    const auto* p = static_cast<const uint8_t*>(data);
    buf.insert(buf.end(), p, p + len);
}

void Message::align()
{
    buf.resize(NLMSG_ALIGN(buf.size()), 0);
}

void Message::attr(uint16_t type, const void* data, size_t len)
{
    align();
    rtattr a{};
    a.rta_type = type;
    a.rta_len = static_cast<unsigned short>(RTA_LENGTH(len));
    append(&a, sizeof(a));
    append(data, len);
    align();
}

void Message::attrString(uint16_t type, const std::string& s)
{
    attr(type, s.c_str(), s.size() + 1);
}

size_t Message::beginNest(uint16_t type)
{
    align();
    const size_t offset = buf.size();
    rtattr a{};
    a.rta_type = type;
    append(&a, sizeof(a));
    return offset;
}

void Message::endNest(size_t offset)
{
    align();
    auto* a = reinterpret_cast<rtattr*>(buf.data() + offset);
    a->rta_len = static_cast<unsigned short>(buf.size() - offset);
}

const std::vector<uint8_t>& Message::finish(uint32_t seq)
{
    align();
    auto* h = reinterpret_cast<nlmsghdr*>(buf.data());
    h->nlmsg_len = static_cast<uint32_t>(buf.size());
    h->nlmsg_seq = seq;
    return buf;
}

Socket::Socket()
{
    fd = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd >= 0)
    {
        sockaddr_nl addr{};
        addr.nl_family = AF_NETLINK;
        if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
        {
            ::close(fd);
            fd = -1;
        }
    }
}

Socket::~Socket()
{
    if (fd >= 0)
    {
        ::close(fd);
    }
}

Status Socket::transact(Message& m)
{
    if (fd < 0)
    {
        return fail(std::string(msg::BackendApplyFailed),
                    "netlink socket unavailable");
    }
    const uint32_t mySeq = seq++;
    const auto& bytes = m.finish(mySeq);
    if (::send(fd, bytes.data(), bytes.size(), 0) < 0)
    {
        return fail(std::string(msg::BackendApplyFailed),
                    std::format("netlink send: {}", std::strerror(errno)));
    }
    std::array<uint8_t, 8192> reply{};
    for (;;)
    {
        ssize_t n = ::recv(fd, reply.data(), reply.size(), 0);
        if (n < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return fail(std::string(msg::BackendApplyFailed),
                        std::format("netlink recv: {}", std::strerror(errno)));
        }
        auto len = static_cast<unsigned int>(n);
        for (auto* h = reinterpret_cast<nlmsghdr*>(reply.data());
             NLMSG_OK(h, len); h = NLMSG_NEXT(h, len))
        {
            if (h->nlmsg_seq != mySeq || h->nlmsg_type != NLMSG_ERROR)
            {
                continue;
            }
            const auto* err = static_cast<const nlmsgerr*>(NLMSG_DATA(h));
            if (err->error == 0)
            {
                return ok();
            }
            return fail(std::string(msg::BackendApplyFailed),
                        std::format("netlink: {}", std::strerror(-err->error)));
        }
    }
}

namespace
{

Message linkMessage(uint16_t type, uint16_t flags, int ifindex,
                    unsigned char family = AF_UNSPEC)
{
    Message m(type, flags);
    ifinfomsg ifi{};
    ifi.ifi_family = family;
    ifi.ifi_index = ifindex;
    m.putHeader(ifi);
    return m;
}

} // namespace

Status setLinkUp(Socket& s, int ifindex, bool up)
{
    Message m(RTM_NEWLINK, 0);
    ifinfomsg ifi{};
    ifi.ifi_family = AF_UNSPEC;
    ifi.ifi_index = ifindex;
    ifi.ifi_flags = up ? IFF_UP : 0;
    ifi.ifi_change = IFF_UP;
    m.putHeader(ifi);
    return s.transact(m);
}

Status setMtu(Socket& s, int ifindex, uint32_t mtu)
{
    auto m = linkMessage(RTM_NEWLINK, 0, ifindex);
    m.attrU32(IFLA_MTU, mtu);
    return s.transact(m);
}

Status setMaster(Socket& s, int ifindex, int masterIfindex)
{
    auto m = linkMessage(RTM_NEWLINK, 0, ifindex);
    m.attrU32(IFLA_MASTER, static_cast<uint32_t>(masterIfindex));
    return s.transact(m);
}

Status createBridge(Socket& s, const std::string& name, bool vlanFiltering)
{
    auto m = linkMessage(RTM_NEWLINK, NLM_F_CREATE | NLM_F_EXCL, 0);
    m.attrString(IFLA_IFNAME, name);
    auto info = m.beginNest(IFLA_LINKINFO);
    m.attrString(IFLA_INFO_KIND, "bridge");
    auto data = m.beginNest(IFLA_INFO_DATA);
    m.attrU8(IFLA_BR_VLAN_FILTERING, vlanFiltering ? 1 : 0);
    m.endNest(data);
    m.endNest(info);
    return s.transact(m);
}

Status setBridgeStp(Socket& s, int bridgeIfindex, bool enabled)
{
    // With STP enabled the kernel calls /sbin/bridge-stp, which hands the
    // bridge to mstpd for RSTP/MSTP in user space.
    auto m = linkMessage(RTM_NEWLINK, 0, bridgeIfindex);
    auto info = m.beginNest(IFLA_LINKINFO);
    m.attrString(IFLA_INFO_KIND, "bridge");
    auto data = m.beginNest(IFLA_INFO_DATA);
    m.attrU32(IFLA_BR_STP_STATE, enabled ? 1 : 0);
    m.endNest(data);
    m.endNest(info);
    return s.transact(m);
}

Status bridgeVlan(Socket& s, int ifindex, uint16_t start, uint16_t end,
                  bool pvid, bool untagged, bool add, bool self)
{
    auto m = linkMessage(add ? RTM_SETLINK : RTM_DELLINK, 0, ifindex,
                         AF_BRIDGE);
    auto spec = m.beginNest(IFLA_AF_SPEC);
    if (self)
    {
        m.attrU16(IFLA_BRIDGE_FLAGS, BRIDGE_FLAGS_SELF);
    }
    uint16_t flags = 0;
    if (pvid)
    {
        flags |= BRIDGE_VLAN_INFO_PVID;
    }
    if (untagged)
    {
        flags |= BRIDGE_VLAN_INFO_UNTAGGED;
    }
    if (start == end)
    {
        bridge_vlan_info info{flags, start};
        m.attr(IFLA_BRIDGE_VLAN_INFO, &info, sizeof(info));
    }
    else
    {
        bridge_vlan_info first{
            static_cast<uint16_t>(flags | BRIDGE_VLAN_INFO_RANGE_BEGIN), start};
        bridge_vlan_info last{
            static_cast<uint16_t>(flags | BRIDGE_VLAN_INFO_RANGE_END), end};
        m.attr(IFLA_BRIDGE_VLAN_INFO, &first, sizeof(first));
        m.attr(IFLA_BRIDGE_VLAN_INFO, &last, sizeof(last));
    }
    m.endNest(spec);
    return s.transact(m);
}

Status createBond(Socket& s, const std::string& name, bool lacp,
                  bool fastRate, uint32_t minLinks)
{
    auto m = linkMessage(RTM_NEWLINK, NLM_F_CREATE, 0);
    m.attrString(IFLA_IFNAME, name);
    auto info = m.beginNest(IFLA_LINKINFO);
    m.attrString(IFLA_INFO_KIND, "bond");
    auto data = m.beginNest(IFLA_INFO_DATA);
    // 4 = 802.3ad (LACP), 2 = balance-xor (static, hash-based).
    m.attrU8(IFLA_BOND_MODE, lacp ? 4 : 2);
    if (lacp)
    {
        m.attrU8(IFLA_BOND_AD_LACP_RATE, fastRate ? 1 : 0);
    }
    m.attrU32(IFLA_BOND_MIN_LINKS, minLinks);
    m.endNest(data);
    m.endNest(info);
    return s.transact(m);
}

Status deleteLink(Socket& s, int ifindex)
{
    auto m = linkMessage(RTM_DELLINK, 0, ifindex);
    return s.transact(m);
}

} // namespace switchbe::nl

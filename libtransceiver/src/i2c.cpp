// SPDX-License-Identifier: Apache-2.0
#include "transceiver/i2c.hpp"

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <format>

namespace transceiver
{

I2cDevice::I2cDevice(int bus, uint8_t address) : address(address)
{
    const auto path = std::format("/dev/i2c-{}", bus);
    fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
}

I2cDevice::~I2cDevice()
{
    if (fd >= 0)
    {
        ::close(fd);
    }
}

std::optional<std::vector<uint8_t>> I2cDevice::read(uint8_t offset, size_t len)
{
    if (fd < 0 || len == 0 || len > 128)
    {
        return std::nullopt;
    }
    std::vector<uint8_t> out(len);
    i2c_msg msgs[2]{};
    msgs[0].addr = address;
    msgs[0].flags = 0;
    msgs[0].len = 1;
    msgs[0].buf = &offset;
    msgs[1].addr = address;
    msgs[1].flags = I2C_M_RD;
    msgs[1].len = static_cast<uint16_t>(len);
    msgs[1].buf = out.data();
    i2c_rdwr_ioctl_data xfer{msgs, 2};
    if (::ioctl(fd, I2C_RDWR, &xfer) != 2)
    {
        return std::nullopt;
    }
    return out;
}

bool I2cDevice::write(uint8_t offset, const std::vector<uint8_t>& data)
{
    if (fd < 0 || data.size() > 8) // modules accept short writes only
    {
        return false;
    }
    std::vector<uint8_t> buf{offset};
    buf.insert(buf.end(), data.begin(), data.end());
    i2c_msg msg{};
    msg.addr = address;
    msg.len = static_cast<uint16_t>(buf.size());
    msg.buf = buf.data();
    i2c_rdwr_ioctl_data xfer{&msg, 1};
    return ::ioctl(fd, I2C_RDWR, &xfer) == 1;
}

std::optional<PageImage> readPage(I2cDevice& dev, uint8_t page, uint8_t bank)
{
    // CMIS: byte 126 = bank select, byte 127 = page select. SFF-8636 has
    // only byte 127; writing 126 is harmless there (reserved) but skip it
    // for bank 0 to be safe.
    if (bank != 0 && !dev.write(126, {bank}))
    {
        return std::nullopt;
    }
    if (!dev.write(127, {page}))
    {
        return std::nullopt;
    }
    PageImage img{};
    auto lower = dev.read(0, 128);
    auto upper = dev.read(128, 128);
    if (!lower || !upper)
    {
        return std::nullopt;
    }
    std::ranges::copy(*lower, img.begin());
    std::ranges::copy(*upper, img.begin() + 128);
    return img;
}

} // namespace transceiver

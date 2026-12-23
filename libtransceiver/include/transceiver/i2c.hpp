// SPDX-License-Identifier: Apache-2.0
//
// Module access through the kernel's i2c-dev and i2c-mux framework. Never
// bypass the mux driver: it serialises access with every other daemon.
#pragma once

#include "transceiver/module.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace transceiver
{

class I2cDevice
{
  public:
    /// `bus` is the mux channel's adapter number, e.g. 24 for /dev/i2c-24.
    I2cDevice(int bus, uint8_t address = 0x50);
    ~I2cDevice();
    I2cDevice(const I2cDevice&) = delete;
    I2cDevice& operator=(const I2cDevice&) = delete;

    bool isOpen() const
    {
        return fd >= 0;
    }
    std::optional<std::vector<uint8_t>> read(uint8_t offset, size_t len);
    bool write(uint8_t offset, const std::vector<uint8_t>& data);

  private:
    int fd = -1;
    uint8_t address;
};

/// Reads a full PageImage, selecting bank and page through bytes 126/127.
std::optional<PageImage> readPage(I2cDevice& dev, uint8_t page,
                                  uint8_t bank = 0);

} // namespace transceiver

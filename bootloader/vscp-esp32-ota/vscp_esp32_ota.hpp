#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <esp_ota_ops.h>

namespace vscp {

struct Event {
    uint16_t vscp_class{};
    uint16_t type{};
    uint8_t sender{};  // CAN4VSCP source nickname
    uint8_t size{};
    std::array<uint8_t, 8> data{};
};

class Esp32Ota final {
public:
    enum class ActivationCrc { SumOfBlocks, WholeImage };
    enum class Action { Ignored, Handled, RebootAfterTx };
    using Send = void (*)(void *context, const Event &event);
    static constexpr uint32_t block_size = 256;

    Esp32Ota(uint8_t nickname, std::array<uint8_t, 16> guid,
             Send send, void *context, ActivationCrc mode = ActivationCrc::SumOfBlocks);
    ~Esp32Ota();
    Esp32Ota(const Esp32Ota &) = delete;
    Esp32Ota &operator=(const Esp32Ota &) = delete;

    // Call all methods from the same task. now_ms uses a monotonic clock.
    Action receive(const Event &event, uint16_t page, bool allow_enter, uint64_t now_ms);
    void poll(uint64_t now_ms);
    void abort();
    bool active() const { return partition_ != nullptr; }

private:
    void reply(uint16_t type, const uint8_t *data = nullptr, uint8_t size = 0);
    void advertise();

    uint8_t nickname_;
    std::array<uint8_t, 16> guid_;
    Send send_;
    void *context_;
    ActivationCrc mode_;
    const esp_partition_t *partition_{};
    esp_ota_handle_t handle_{};
    bool writing_{};
    bool receiving_{};
    bool reboot_pending_{};
    uint8_t owner_{};
    uint64_t last_ms_{};
    uint32_t next_block_{};
    size_t used_{};
    uint16_t sum_{};
    uint16_t image_crc_{0xffff};
    std::array<uint8_t, block_size> block_{};
};

}  // namespace vscp

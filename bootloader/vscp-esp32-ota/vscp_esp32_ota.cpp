#include "vscp_esp32_ota.hpp"

#include <algorithm>

namespace vscp {
namespace {
enum Type : uint16_t {
    Enter = 12, BootAck = 13, BootNack = 14, Start = 15, Data = 16,
    BlockAck = 17, Program = 19, ProgramAck = 20, ProgramNack = 21,
    Activate = 22, ActivateAck = 48, ActivateNack = 49,
    StartAck = 50, StartNack = 51, ChunkAck = 52, ChunkNack = 53,
    Check = 54, Abort = 55, AbortAck = 56
};

uint32_t read_be32(const uint8_t *p)
{
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) |
           (uint32_t{p[2]} << 8) | p[3];
}

void write_be32(uint8_t *p, uint32_t value)
{
    for (int i = 3; i >= 0; --i) {
        p[i] = static_cast<uint8_t>(value);
        value >>= 8;
    }
}

uint16_t crc16(uint16_t crc, const uint8_t *data, size_t size)
{
    for (size_t i = 0; i < size; ++i) {
        crc ^= uint16_t{data[i]} << 8;
        for (int bit = 0; bit < 8; ++bit) {
            const uint16_t shifted = static_cast<uint16_t>(crc << 1);
            crc = (crc & 0x8000) ? shifted ^ 0x1021 : shifted;
        }
    }
    return crc;
}
}  // namespace

Esp32Ota::Esp32Ota(uint8_t nickname, std::array<uint8_t, 16> guid,
                   Send send, void *context, ActivationCrc mode)
    : nickname_(nickname), guid_(guid), send_(send), context_(context), mode_(mode)
{
}

Esp32Ota::~Esp32Ota() { abort(); }

void Esp32Ota::abort()
{
    if (reboot_pending_) {
        return;
    }
    if (writing_) {
        esp_ota_abort(handle_);
    }
    partition_ = nullptr;
    writing_ = false;
    receiving_ = false;
    next_block_ = 0;
    used_ = 0;
    sum_ = 0;
    image_crc_ = 0xffff;
}

void Esp32Ota::poll(uint64_t now_ms)
{
    if (active() && now_ms - last_ms_ >= 30000) {
        abort();
    }
}

void Esp32Ota::reply(uint16_t type, const uint8_t *data, uint8_t size)
{
    Event out{};
    out.type = type;
    out.sender = nickname_;
    out.size = size;
    if (size) {
        std::copy_n(data, size, out.data.begin());
    }
    send_(context_, out);
}

void Esp32Ota::advertise()
{
    uint8_t response[8];
    write_be32(response, block_size);
    write_be32(response + 4, partition_->size / block_size);
    reply(BootAck, response, sizeof response);
}

Esp32Ota::Action Esp32Ota::receive(const Event &event, uint16_t page,
                                   bool allow_enter, uint64_t now_ms)
{
    poll(now_ms);
    if (event.vscp_class != 0 || event.size > event.data.size()) {
        return Action::Ignored;
    }
    if (reboot_pending_) {
        if (event.sender == owner_ && event.type == Activate && event.size == 2 &&
            (uint16_t{event.data[0]} << 8 | event.data[1]) ==
                (mode_ == ActivationCrc::SumOfBlocks ? sum_ : image_crc_)) {
            reply(ActivateAck);
            return Action::RebootAfterTx;
        }
        return Action::Ignored;
    }

    const uint8_t *data = event.data.data();
    if (event.type == Enter) {
        if (event.size != 8 || data[0] != nickname_ ||
            data[2] != guid_[0] || data[3] != guid_[3] ||
            data[4] != guid_[5] || data[5] != guid_[7] ||
            data[6] != (page >> 8) || data[7] != (page & 0xff)) {
            return Action::Ignored;
        }
        if (data[1] != 0 || !allow_enter || (active() && event.sender != owner_)) {
            reply(BootNack);
            return Action::Handled;
        }
        if (!active()) {
            const auto *candidate = esp_ota_get_next_update_partition(nullptr);
            const auto *boot = esp_ota_get_boot_partition();
            const auto *running = esp_ota_get_running_partition();
            if (!candidate || !boot || !running || candidate->size < block_size ||
                candidate->address == boot->address || candidate->address == running->address) {
                reply(BootNack);
                return Action::Handled;
            }
            partition_ = candidate;
            owner_ = event.sender;
        }
        last_ms_ = now_ms;
        advertise();
        return Action::Handled;
    }

    if (!active() || event.sender != owner_) {
        return Action::Ignored;
    }

    switch (event.type) {
    case Check:
        advertise();
        break;
    case Abort:
        abort();
        reply(AbortAck);
        break;
    case Start:
        if (event.size < 4 || event.size > 6 || read_be32(data) != next_block_ ||
            next_block_ >= partition_->size / block_size ||
            (event.size >= 5 && data[4] != 0) || (event.size == 6 && data[5] != 0)) {
            reply(StartNack);
            break;
        }
        used_ = 0;
        receiving_ = true;
        reply(StartAck);
        break;
    case Data:
        if (!receiving_ || !event.size || event.size > block_.size() - used_) {
            reply(ChunkNack);
            break;
        }
        std::copy_n(data, event.size, block_.begin() + used_);
        used_ += event.size;
        reply(ChunkAck);
        if (used_ == block_.size()) {
            const uint16_t crc = crc16(0xffff, block_.data(), block_.size());
            uint8_t response[6]{static_cast<uint8_t>(crc >> 8), static_cast<uint8_t>(crc)};
            write_be32(response + 2, next_block_);
            reply(BlockAck, response, sizeof response);
        }
        break;
    case Program: {
        const uint32_t index = event.size == 4 ? read_be32(data) : next_block_;
        uint8_t failure[5]{1};
        write_be32(failure + 1, index);
        if (event.size == 4 && !receiving_ && next_block_ && index == next_block_ - 1) {
            reply(ProgramAck, data, 4);
            break;
        }
        if (event.size != 4 || !receiving_ || index != next_block_ || used_ != block_.size()) {
            reply(ProgramNack, failure, sizeof failure);
            break;
        }
        if (!writing_) {
            if (esp_ota_begin(partition_, OTA_WITH_SEQUENTIAL_WRITES, &handle_) != ESP_OK) {
                abort();
                reply(ProgramNack, failure, sizeof failure);
                break;
            }
            writing_ = true;
        }
        if (esp_ota_write(handle_, block_.data(), block_.size()) != ESP_OK) {
            abort();
            reply(ProgramNack, failure, sizeof failure);
            break;
        }
        sum_ = static_cast<uint16_t>(sum_ + crc16(0xffff, block_.data(), block_.size()));
        image_crc_ = crc16(image_crc_, block_.data(), block_.size());
        ++next_block_;
        receiving_ = false;
        reply(ProgramAck, data, 4);
        break;
    }
    case Activate: {
        const uint16_t expected = mode_ == ActivationCrc::SumOfBlocks ? sum_ : image_crc_;
        if (event.size != 2 || receiving_ || !writing_ ||
            (uint16_t{data[0]} << 8 | data[1]) != expected) {
            reply(ActivateNack);
            break;
        }
        const auto error = esp_ota_end(handle_);
        writing_ = false;
        if (error != ESP_OK || esp_ota_set_boot_partition(partition_) != ESP_OK) {
            abort();
            reply(ActivateNack);
            break;
        }
        partition_ = nullptr;
        reboot_pending_ = true;
        reply(ActivateAck);
        return Action::RebootAfterTx;
    }
    default:
        return Action::Ignored;
    }
    last_ms_ = now_ms;
    return Action::Handled;
}
}  // namespace vscp

#pragma once
#include <opus.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace voice {

const int sampleRate = 24000;
const int frameSize = 480;
const int maxSamples = sampleRate * 2;
// The engine reads voice data into a 4096 byte stack buffer, never exceed this
const int maxPacket = 4096;

inline uint32_t crc32(const uint8_t *data, int length) {
    uint32_t crc = 0xFFFFFFFF;
    for (int i = 0; i < length; i++) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; bit++) crc = (crc >> 1) ^ (0xEDB88320 & (0u - (crc & 1)));
    }
    return ~crc;
}

inline uint16_t read16(const uint8_t *data) {
    return (uint16_t)(data[0] | (data[1] << 8));
}

inline void write16(uint8_t *data, int value) {
    data[0] = (uint8_t)value;
    data[1] = (uint8_t)(value >> 8);
}

struct Codec {
    OpusDecoder *decoder = nullptr;
    OpusEncoder *encoder = nullptr;
    int decodeSequence = 0;
    int encodeSequence = 0;
    std::vector<int16_t> pending;

    Codec() = default;
    Codec(const Codec &) = delete;

    void release() {
        if (decoder) opus_decoder_destroy(decoder);
        if (encoder) opus_encoder_destroy(encoder);
        decoder = nullptr;
        encoder = nullptr;
        decodeSequence = 0;
        encodeSequence = 0;
        pending.clear();
    }

    ~Codec() {
        release();
    }

    // Packet layout: steamid64, then opcodes, then a CRC32 of everything before it
    bool decode(const uint8_t *packet, int length, std::vector<int16_t> &pcm, bool &ended) {
        pcm.clear();
        ended = false;
        if (length < 12) return false;

        uint32_t crc;
        std::memcpy(&crc, packet + length - 4, 4);
        if (crc != crc32(packet, length - 4)) return false;

        if (!decoder) {
            int error;
            decoder = opus_decoder_create(sampleRate, 1, &error);
            if (!decoder) return false;
        }

        const uint8_t *cursor = packet + 8;
        const uint8_t *end = packet + length - 4;

        while (cursor < end) {
            uint8_t opcode = *cursor++;
            if (end - cursor < 2) return false;
            int value = read16(cursor);
            cursor += 2;

            if (opcode == 11) continue;

            if (opcode == 0) {
                pcm.resize(std::min<size_t>(pcm.size() + value, maxSamples));
                continue;
            }

            if (opcode != 6 || end - cursor < value) return false;
            if (!decodeFrames(cursor, value, pcm, ended)) return false;
            cursor += value;
        }

        return true;
    }

    bool decodeFrame(const uint8_t *data, int length, std::vector<int16_t> &pcm) {
        int16_t frame[frameSize * 6];
        int samples = opus_decode(decoder, data, length, frame, data ? frameSize * 6 : frameSize, 0);
        if (samples < 0 || pcm.size() + samples > (size_t)maxSamples) return false;
        pcm.insert(pcm.end(), frame, frame + samples);
        return true;
    }

    bool decodeFrames(const uint8_t *cursor, int length, std::vector<int16_t> &pcm, bool &ended) {
        const uint8_t *end = cursor + length;

        while (end - cursor >= 2) {
            int size = read16(cursor);
            cursor += 2;

            if (size == 0xFFFF) {
                opus_decoder_ctl(decoder, OPUS_RESET_STATE);
                decodeSequence = 0;
                ended = true;
                continue;
            }

            if (end - cursor < 2) return false;
            int sequence = read16(cursor);
            cursor += 2;
            if (size == 0 || end - cursor < size) return false;

            if (sequence < decodeSequence) {
                opus_decoder_ctl(decoder, OPUS_RESET_STATE);
            } else {
                for (int lost = std::min(sequence - decodeSequence, 10); lost > 0; lost--) {
                    if (!decodeFrame(nullptr, 0, pcm)) return false;
                }
            }

            decodeSequence = sequence + 1;
            if (!decodeFrame(cursor, size, pcm)) return false;
            cursor += size;
        }

        return true;
    }

    // Returns the packet size, or 0 if there is nothing to send yet
    int encode(const uint8_t *steamID, const std::vector<int16_t> &pcm, bool ended, uint8_t *out) {
        if (!encoder) {
            int error;
            encoder = opus_encoder_create(sampleRate, 1, OPUS_APPLICATION_VOIP, &error);
            if (!encoder) return 0;
            opus_encoder_ctl(encoder, OPUS_SET_BITRATE(32000));
        }

        pending.insert(pending.end(), pcm.begin(), pcm.end());
        if (ended && pending.size() % frameSize) pending.resize(pending.size() + frameSize - pending.size() % frameSize);

        std::memcpy(out, steamID, 8);
        out[8] = 11;
        write16(out + 9, sampleRate);
        out[11] = 6;

        const int reserved = 2 + 4;
        int position = 14;
        size_t used = 0;

        while (pending.size() - used >= (size_t)frameSize) {
            int space = maxPacket - reserved - position - 4;
            if (space < 16) break;

            int size = opus_encode(encoder, pending.data() + used, frameSize, out + position + 4, std::min(space, 1275));
            if (size <= 0) break;

            write16(out + position, size);
            write16(out + position + 2, encodeSequence++);
            position += 4 + size;
            used += frameSize;
        }

        pending.erase(pending.begin(), pending.begin() + used);

        if (ended) {
            write16(out + position, 0xFFFF);
            position += 2;
            opus_encoder_ctl(encoder, OPUS_RESET_STATE);
            encodeSequence = 0;
            pending.clear();
        }

        if (position == 14) return 0;

        write16(out + 12, position - 14);
        uint32_t crc = crc32(out, position);
        std::memcpy(out + position, &crc, 4);
        return position + 4;
    }
};

}

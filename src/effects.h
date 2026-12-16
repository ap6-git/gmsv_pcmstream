#pragma once
#include "voice.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace effects {

enum Type { Pitch, Desample, Bitcrush, Robot, Lowpass, Highpass, Echo, Gain, Count };

const char *const names[Count] = {"pitch", "desample", "bitcrush", "robot", "lowpass", "highpass", "echo", "gain"};

const float pi = 3.14159265f;
const int ringSize = voice::sampleRate;
const int pitchWindow = 960;

// Second order Butterworth, 12 dB per octave
struct Filter {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float x1 = 0, x2 = 0, y1 = 0, y2 = 0;

    void tune(float cutoff, bool high) {
        float angle = 2 * pi * std::max(10.0f, std::min(cutoff, 11000.0f)) / voice::sampleRate;
        float cosine = std::cos(angle);
        float alpha = std::sin(angle) * 0.70710678f;
        float a0 = 1 + alpha;

        b1 = (high ? -(1 + cosine) : 1 - cosine) / a0;
        b0 = b2 = std::fabs(b1) / 2;
        a1 = -2 * cosine / a0;
        a2 = (1 - alpha) / a0;
    }

    float apply(float sample) {
        float result = b0 * sample + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = sample;
        y2 = y1;
        y1 = result;
        return result;
    }
};

struct Chain {
    float values[Count] = {};
    float robotPhase = 0, pitchPhase = 0;
    Filter low, high;
    int held = 0, holdCount = 0, pitchHead = 0, echoHead = 0;
    std::vector<float> pitchRing, echoRing;

    bool active() const {
        for (float value : values) {
            if (value > 0) return true;
        }
        return false;
    }

    void reset() {
        *this = Chain();
    }

    float shift(float sample) {
        if (pitchRing.empty()) pitchRing.assign(ringSize, 0);
        pitchRing[pitchHead] = sample;

        pitchPhase += (1.0f - values[Pitch]) / pitchWindow;
        pitchPhase -= std::floor(pitchPhase);

        float result = 0;
        for (int tap = 0; tap < 2; tap++) {
            float phase = pitchPhase + tap * 0.5f;
            phase -= std::floor(phase);

            float position = pitchHead - phase * pitchWindow;
            if (position < 0) position += ringSize;
            int index = (int)position;
            float fraction = position - index;
            float value = pitchRing[index % ringSize] * (1 - fraction) + pitchRing[(index + 1) % ringSize] * fraction;

            result += value * (1 - std::fabs(2 * phase - 1));
        }

        pitchHead = (pitchHead + 1) % ringSize;
        return result;
    }

    void process(std::vector<int16_t> &pcm) {
        if (values[Lowpass] > 0) low.tune(values[Lowpass], false);
        if (values[Highpass] > 0) high.tune(values[Highpass], true);

        for (int16_t &out : pcm) {
            float sample = out;

            if (values[Pitch] > 0) sample = shift(sample);

            if (values[Desample] > 1) {
                if (holdCount <= 0) {
                    held = (int)sample;
                    holdCount = (int)values[Desample];
                }
                holdCount--;
                sample = (float)held;
            }

            if (values[Bitcrush] > 0) sample = std::trunc(sample / values[Bitcrush]) * values[Bitcrush];

            if (values[Robot] > 0) {
                sample *= std::sin(robotPhase);
                robotPhase = std::fmod(robotPhase + 2 * pi * values[Robot] / voice::sampleRate, 2 * pi);
            }

            if (values[Lowpass] > 0) sample = low.apply(sample);
            if (values[Highpass] > 0) sample = high.apply(sample);

            if (values[Echo] > 0) {
                if (echoRing.empty()) echoRing.assign(ringSize, 0);
                int delay = std::max(1, std::min(ringSize - 1, (int)(values[Echo] * voice::sampleRate)));
                sample += echoRing[(echoHead - delay + ringSize) % ringSize] * 0.45f;
                echoRing[echoHead] = sample;
                echoHead = (echoHead + 1) % ringSize;
            }

            if (values[Gain] > 0) sample *= values[Gain];

            out = (int16_t)std::max(-32768.0f, std::min(32767.0f, sample));
        }
    }
};

}

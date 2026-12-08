/*
 * This file is part of sidplayfp, a SID player engine.
 *
 * Copyright 2011-2026 Leandro Nini <drfiemost@users.sourceforge.net>
 * Copyright 2007-2010 Antti Lankila
 * Copyright (C) 2000 Simon White
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301  USA
 */

#ifndef MIXER_H
#define MIXER_H

#include "Limiter.h"

#include <stdint.h>

#include <numeric>
#include <vector>

#include "sidcxx11.h"
#include "sidlib_features.h"

#ifdef FEAT_SID_V5
#  include <sidplayfp/SidTuneInfo.h>
#endif

#if defined(HAVE_CXX20) && defined(__cpp_lib_math_constants)
#  include <numbers>
#endif

/**
 * This class implements the mixer.
 */
class Mixer
{
private:
    // random number generator for dithering
    template <int MAX_VAL>
    class randomLCG
    {
    static_assert((MAX_VAL > 0) && ((MAX_VAL & (MAX_VAL - 1)) == 0), "MAX_VAL must be a power of two");

    private:
        uint32_t rand_seed;

    public:
        explicit randomLCG(uint32_t seed) :
            rand_seed(seed)
        {}

        int get()
        {
            rand_seed = (214013 * rand_seed + 2531011);
            return static_cast<int>((rand_seed >> 16) & (MAX_VAL-1));
        }
    };

private:
    static constexpr int_least32_t SCALE_FACTOR = 1 << 16;

#if defined(HAVE_CXX20) && defined(__cpp_lib_math_constants)
    static constexpr double SQRT_2 = std::numbers::sqrt2;
    static constexpr double SQRT_3 = std::numbers::sqrt3;
#else
    static constexpr double SQRT_2 = 1.41421356237;
    static constexpr double SQRT_3 = 1.73205080757;
#endif

    static constexpr int_least32_t SCALE[3] = {
        SCALE_FACTOR,                                               // 1 chip, no scale
        static_cast<int_least32_t>((1.0 / SQRT_2) * SCALE_FACTOR),  // 2 chips, scale by sqrt(2)
        static_cast<int_least32_t>((1.0 / SQRT_3) * SCALE_FACTOR)   // 3 chips, scale by sqrt(3)
    };

    static constexpr int_least32_t scaleFactor(int_least32_t n)
    {
        return static_cast<int_least32_t>((1.0 / std::sqrt(static_cast<double>(n))) * SCALE_FACTOR);
    }

private:
    using mixer_func_t = int_least32_t (Mixer::*)() const;

    using scale_func_t = int (Mixer::*)(unsigned int);

public:
    /// Maximum allowed volume, must be a power of 2.
    static constexpr unsigned int VOLUME_MAX = 1024;

private:
    uint_least32_t m_pos = 0;
    uint_least32_t m_dest_size = 0;

    short* m_dest = nullptr;

    unsigned int m_channels = 1;
    unsigned int m_chips;
    int_least32_t m_monoScale = SCALE_FACTOR; // mono scale for more than 3 chips
    int m_oldRandomValue = 0;
    unsigned int m_fastForwardFactor = 1;

    int_least32_t m_volume;
    scale_func_t m_scale;

    std::vector<int_least32_t> m_iSamples;
    std::vector<int_least32_t> m_gainL; // per chip gain of the left channel, panned stereo only
    std::vector<int_least32_t> m_gainR; // per chip gain of the right channel, panned stereo only
    std::vector<short> m_buffer;
    std::vector<mixer_func_t> m_mix;

    randomLCG<VOLUME_MAX> m_rand;

private:
    int_least32_t triangularDithering()
    {
        const int prevValue = m_oldRandomValue;
        m_oldRandomValue = m_rand.get();
        return static_cast<int_least32_t>(m_oldRandomValue - prevValue);
    }

    int scale(unsigned int ch)
    {
        const int_least32_t sample = (this->*(m_mix[ch]))();
        // Divide signed, an unsigned divisor wraps negative samples
        return (sample * m_volume + triangularDithering()) / static_cast<int_least32_t>(VOLUME_MAX);
    }

    int noScale(unsigned int ch)
    {
        return (this->*(m_mix[ch]))();
    }

    /*
     * Channel matrix
     *
     *   C1
     * L 1.0
     * R 1.0
     *
     *   C1    C2
     * L 1.0   0.5
     * R 0.5   1.0
     *
     *   C1    C2    C3
     * L 1.0   1.0   0.5
     * R 0.5   1.0   1.0
     */

    // Mono mixing
    template <unsigned int Chips>
    int_least32_t mono() const
    {
        static_assert((Chips >= 1) && (Chips <= 3), "Unsupported number of chips");
        int_least64_t res = std::accumulate(m_iSamples.begin(), m_iSamples.end(), int_least64_t(0));
        return static_cast<int_least32_t>((res * SCALE[Chips-1]) / SCALE_FACTOR);
    }

    // Mono mixing for more than 3 chips, scale by 1/chips
    int_least32_t monoN() const
    {
        int_least64_t res = std::accumulate(m_iSamples.begin(), m_iSamples.end(), int_least64_t(0));
        return static_cast<int_least32_t>((res * m_monoScale) / SCALE_FACTOR);
    }

    // Panned stereo mixing, int64 accumulate of sample * gain
    int_least32_t stereoGeneric(const std::vector<int_least32_t> &gain) const
    {
        int_least64_t res = std::inner_product(m_iSamples.begin(), m_iSamples.end(), gain.begin(), int_least64_t(0));
        return static_cast<int_least32_t>(res / SCALE_FACTOR);
    }

    int_least32_t stereo_ch1_Generic() const { return stereoGeneric(m_gainL); }
    int_least32_t stereo_ch2_Generic() const { return stereoGeneric(m_gainR); }

    // Stereo mixing
    int_least32_t stereo_OneChip() const { return m_iSamples[0]; }

    int_least32_t stereo_ch1_TwoChips() const
    {
        return (m_iSamples[0] + 0.5*m_iSamples[1]) * SCALE[1] / SCALE_FACTOR;
    }
    int_least32_t stereo_ch2_TwoChips() const
    {
        return (0.5*m_iSamples[0] + m_iSamples[1]) * SCALE[1] / SCALE_FACTOR;
    }

    int_least32_t stereo_ch1_ThreeChips() const
    {
        return (m_iSamples[0] + m_iSamples[1] + 0.5*m_iSamples[2]) * SCALE[2] / SCALE_FACTOR;
    }
    int_least32_t stereo_ch2_ThreeChips() const
    {
        return (0.5*m_iSamples[0] + m_iSamples[1] + m_iSamples[2]) * SCALE[2] / SCALE_FACTOR;
    }

    inline uint_least32_t mix(short** buffers, uint_least32_t start, uint_least32_t length, short* dest);

public:
    Mixer();

    void initialize(unsigned int chips, bool stereo, bool opl=false);

#ifdef FEAT_SID_V5
    /**
     * Initialize with per chip panning.
     * Panning applies to stereo only, mono or a null pans pointer
     * behave exactly as initialize(chips, stereo).
     *
     * @param pans position of each chip, missing entries count as centered
     */
    void initialize(unsigned int chips, bool stereo, bool opl, const std::vector<SidTuneInfo::pan_t> *pans);
#endif

    void begin(short *buffer, uint_least32_t length);

    void doMix(short** buffers, uint_least32_t samples);

    bool isFull() const { return m_pos >= m_dest_size; }

    void clear() { m_buffer.resize(0); }

    /**
     * Set mixing volumes.
     *
     * @param vol volume, from 0 to #VOLUME_MAX
     */
    void setVolume(unsigned int vol);

    /**
     * Set the fast forward ratio.
     *
     * @param ff the fast forward ratio, from 1 to 32
     * @return true if parameter is valid, false otherwise
     */
    bool setFastForward(unsigned int ff);
};

#endif // MIXER_H


//----------------------------------------------------------------------------
// Description       quantization and production of frame to store
// Author:           Kim Radmacher
// Created on:       
//
// Copyright (C) 2022 Kim Radmacher
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either
// express or implied.
// See the License for the specific language governing permissions
// and limitations under the License.
//----------------------------------------------------------------------------

#include <math.h>
#include "init.h"

#include <stdio.h>
#include <assert.h>

//#define DEBUG

#define CACHE_BITS  32

static void putBits(uint8_t* pBitBuf, uint32_t value, const uint32_t numberOfBits);
static uint8_t writeBits(uint8_t *pBitBuf, uint32_t value, const uint32_t numberOfBits);

const uint32_t bitMask[32 + 1] = 
{
    0x0,        0x1,        0x3,       0x7,       0xf,       0x1f,
    0x3f,       0x7f,       0xff,      0x1ff,     0x3ff,     0x7ff,
    0xfff,      0x1fff,     0x3fff,    0x7fff,    0xffff,    0x1ffff,
    0x3ffff,    0x7ffff,    0xfffff,   0x1fffff,  0x3fffff,  0x7fffff,
    0xffffff,   0x1ffffff,  0x3ffffff, 0x7ffffff, 0xfffffff, 0x1fffffff,
    0x3fffffff, 0x7fffffff, 0xffffffff
};

static uint32_t bitsInCache = 0;
static uint32_t cacheWord = 0;
static uint32_t bitNdx = 0;
static uint32_t validBits = 0;  // valid bits for current frame 
static uint32_t bufSize = 16*1024*1024;    // needs to be 2^x 

int quantization_and_tx_frame(uint32_t bitrate)
{
    uint8_t n_band, scf_ind, sample, N;
    uint32_t total_bit_leng = 0;    // total bits planed to use in current frame

    // mpeg conform header is attached to each frame
    union mpeg_header
    {
        struct
        {
#if 0
            uint16_t sync :12;
            uint8_t mpeg_version :1;
            uint8_t layer :2;
            uint8_t protection :1;     
            uint8_t bitrate :4;
            uint8_t samplerate :2;
            uint8_t padding :1;
            uint8_t priv :1;
            uint8_t channel_mode :2;
            uint8_t mode_ext :2;
            uint8_t copyright :1;
            uint8_t original :1;
            uint8_t emphasis :2;
#else
            uint8_t emphasis :2;
            uint8_t original :1;
            uint8_t copyright :1;
            uint8_t mode_ext :2;
            uint8_t channel_mode :2;
            uint8_t priv :1;
            uint8_t padding :1;
            uint8_t samplerate :2;
            uint8_t bitrate :4;
            uint8_t protection :1;
            uint8_t layer :2;
            uint8_t mpeg_version :1;
            uint16_t sync :12;
#endif
        } mpeg_header_bitwise; // 32 bit

        uint32_t mpeg_header_word;
    };
    
    mpeg_header mph;
    mph.mpeg_header_bitwise.sync = 0xFFF;       // sync
    mph.mpeg_header_bitwise.mpeg_version = 1;   // 1:MPEG Audio
    mph.mpeg_header_bitwise.layer = 3;          // 1:layer III, 2:layer II, 3:layer I
    mph.mpeg_header_bitwise.protection = 1;     // no crc added
    // layer I bitrate index n means n * 32 kbps (1..14), bitrate is checked in main()
    mph.mpeg_header_bitwise.bitrate = bitrate / 32;
    mph.mpeg_header_bitwise.samplerate = 1;     // 0:44.1, 1:48, 2:32 kHz
    mph.mpeg_header_bitwise.padding = 0;        // no padding
    mph.mpeg_header_bitwise.priv = 0;           // not private
    mph.mpeg_header_bitwise.channel_mode = 3;   // 0:stereo, 1:joint stereo, 2:dual channel, 3:mono 
    mph.mpeg_header_bitwise.mode_ext = 0;       // no extension
    mph.mpeg_header_bitwise.copyright = 0;      // no copy
    mph.mpeg_header_bitwise.original = 1;       // original
    mph.mpeg_header_bitwise.emphasis = 0;       // no emphasis

#ifdef DEBUG
    assert(sizeof(mph) == 4);
#endif

#ifdef DEBUG
    printf("mph.mpeg_header_bitwise.sync = 0x%x\n", mph.mpeg_header_bitwise.sync);
    printf("mph.mpeg_header_bitwise.mpeg_version = 0x%x\n", mph.mpeg_header_bitwise.mpeg_version);
    printf("mph.mpeg_header_bitwise.layer = 0x%x\n", mph.mpeg_header_bitwise.layer);
    printf("mph.mpeg_header_bitwise.protection = 0x%x\n", mph.mpeg_header_bitwise.protection);
    printf("mph.mpeg_header_bitwise.bitrate = 0x%x\n", mph.mpeg_header_bitwise.bitrate);
    printf("mph.mpeg_header_bitwise.samplerate = 0x%x\n", mph.mpeg_header_bitwise.samplerate);
    printf("mph.mpeg_header_bitwise.padding = 0x%x\n", mph.mpeg_header_bitwise.padding);
    printf("mph.mpeg_header_bitwise.priv = 0x%x\n", mph.mpeg_header_bitwise.priv);
    printf("mph.mpeg_header_bitwise.channel_mode = 0x%x\n", mph.mpeg_header_bitwise.channel_mode);
    printf("mph.mpeg_header_bitwise.mode_ext = 0x%x\n", mph.mpeg_header_bitwise.mode_ext);
    printf("mph.mpeg_header_bitwise.copyright = 0x%x\n", mph.mpeg_header_bitwise.copyright);
    printf("mph.mpeg_header_bitwise.original = 0x%x\n", mph.mpeg_header_bitwise.original);
    printf("mph.mpeg_header_bitwise.emphasis = 0x%x\n", mph.mpeg_header_bitwise.emphasis);
#endif

    writeBits(pFRAME1, mph.mpeg_header_word, 32);

    if(mph.mpeg_header_bitwise.protection == 0)
    {
        // TODO: add crc
#ifdef DEBUG
        assert(0);
#endif  
    }

    // bit allocation of each subband: ISO code nb means nb+1 bits per sample, 0 means no bits
    for(n_band=0; n_band < BANDSIZE; n_band++)
    {
        uint32_t alloc_code = (BSPL[n_band] > 0) ? (BSPL[n_band] - 1) : 0;
        writeBits(pFRAME1, alloc_code & 0xF, 4);
        total_bit_leng += 4;
    }

    // indices of scalefactor table
    for(n_band=0; n_band < BANDSIZE; n_band++)
    {
        scf_ind = 62;
        if(BSCF[n_band] > 0)
        {
            // Store the scf index only
            // TODO: use a map instead of while
            while(scf[n_band] != table_scf[scf_ind])
            {
                scf_ind--;
            }

            writeBits(pFRAME1, scf_ind & 0x3F, 6);
            total_bit_leng += 6;
        }
    }

    // following frame positions own the bits of quantized subbands
    for(sample=0; sample < 12; sample++) // according to ISO, samples before bands
    {
        for(n_band=0; n_band < BANDSIZE; n_band++)
        {
            N = BSPL[n_band];   // determine number of required bits in subband

            if(N > 0)
            {
                // ISO quantizer: 2^N-1 levels j = -(2^(N-1)-1)..2^(N-1)-1 with value 2*j/(2^N-1),
                // code = j + 2^(N-1) - 1 (offset binary, all ones code is never used)
                int32_t num_levels = (1 << N) - 1;
                int32_t max_level = (1 << (N - 1)) - 1;
                float x_norm = S[n_band][sample] / scf[n_band];
                int32_t level = (int32_t)lroundf(x_norm * num_levels / 2.0f);
                if(level > max_level)
                {
                    level = max_level;
                }
                else if(level < -max_level)
                {
                    level = -max_level;
                }
                writeBits(pFRAME1, (uint32_t)(level + max_level), N);
                total_bit_leng += N;
            }
        }
    }

    // fill the frame up to its fixed length with zero bits (ancillary data)
    int32_t padding_bits = cb - 32 - (int32_t)total_bit_leng;
    if(padding_bits < 0)
    {
        fprintf(stderr, "ERROR: frame uses %d bits, more than the frame length of %d bits\n",
                32 + total_bit_leng, cb);
    }
    while(padding_bits > 0)
    {
        uint32_t chunk_bits = (padding_bits > 16) ? 16 : padding_bits;
        writeBits(pFRAME1, 0, chunk_bits);
        padding_bits -= chunk_bits;
    }

    return validBits;
}

uint8_t writeBits(uint8_t *pBitBuf, uint32_t value, const uint32_t numberOfBits)
{
    const uint32_t validMask = bitMask[numberOfBits];

    // Put always 32 bits into buffer
    if ((bitsInCache + numberOfBits) < CACHE_BITS)
    {
        bitsInCache += numberOfBits;
        cacheWord = (cacheWord << numberOfBits) | (value & validMask);
    }
    else
    {
        int missing_bits = CACHE_BITS - bitsInCache;
        int remaining_bits = numberOfBits - missing_bits;
        value = value & validMask;
        // Avoid shift left by 32 positions
        uint32_t cW = (missing_bits == 32) ? 0 : (cacheWord << missing_bits);
        cW |= (value >> (remaining_bits));

        putBits(pBitBuf, cW, 32);
        
        cacheWord = value;
        bitsInCache = remaining_bits;
      }

     return validBits;
}

void putBits(uint8_t* pBitBuf, uint32_t value, const uint32_t numberOfBits)
{
    if (numberOfBits != 0)
    {
        uint32_t byteOffset0 = bitNdx >> 3;
        uint32_t bitOffset = bitNdx & 0x7;

        bitNdx = (bitNdx + numberOfBits) & (bufSize*8 - 1);
        validBits += numberOfBits;

        uint32_t byteMask = bufSize - 1;

        uint32_t byteOffset1 = (byteOffset0 + 1) & byteMask;
        uint32_t byteOffset2 = (byteOffset0 + 2) & byteMask;
        uint32_t byteOffset3 = (byteOffset0 + 3) & byteMask;

        // Create tmp containing free bits at the left border followed by bits to
        // write, LSB's are cleared, if available Create mask to apply upon all
        // buffer bytes
        uint32_t tmp = (value << (32 - numberOfBits)) >> bitOffset;
        uint32_t mask = ~((bitMask[numberOfBits] << (32 - numberOfBits)) >> bitOffset);

        // read all 4 bytes from buffer and create a 32-bit cache
        uint32_t cache = (((uint32_t)pBitBuf[byteOffset0]) << 24) |
                    (((uint32_t)pBitBuf[byteOffset1]) << 16) |
                    (((uint32_t)pBitBuf[byteOffset2]) << 8) |
                    (((uint32_t)pBitBuf[byteOffset3]) << 0);

        cache = (cache & mask) | tmp;

        pBitBuf[byteOffset0] = (uint8_t)(cache >> 24);
        pBitBuf[byteOffset1] = (uint8_t)(cache >> 16);
        pBitBuf[byteOffset2] = (uint8_t)(cache >> 8);
        pBitBuf[byteOffset3] = (uint8_t)(cache >> 0);

        if ((bitOffset + numberOfBits) > 32)
        {
            uint32_t byteOffset4 = (byteOffset0 + 4) & byteMask;
            // remaining bits: in range 1..7
            // replace MSBits of next byte in buffer by LSBits of "value"
            int bits = (bitOffset + numberOfBits) & 7;
            cache = (uint32_t)pBitBuf[byteOffset4] & (~(bitMask[bits] << (8 - bits)));
            cache |= value << (8 - bits);
            pBitBuf[byteOffset4] = (uint8_t)cache;
        }
    }
}

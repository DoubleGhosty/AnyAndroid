/*
 * Copyright (C) 2008 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// The tones of android.media.ToneGenerator: AOSP's frameworks/av, media/libaudioclient/ToneGenerator.cpp and its header at
// android-17.0.0_r1 (sToneDescriptors, sToneMappingTable), the numbers alone, by the values of ToneGenerator.TONE_*.
#pragma once

#include <cstdint>

namespace aa::tone_tables {

constexpr uint32_t kForever = 0xFFFFFFFF;

struct Segment {
  uint32_t milliseconds;    // 0: the end of the tone
  uint16_t frequencies[4];  // in Hz, up to the first 0; none: silence
  uint16_t loops;           // how many times to go back to the segment `loop_to` after this one
  uint16_t loop_to;
};

struct Tone {
  Segment segments[13];
  uint32_t repeats;  // of the whole, from the segment `repeat_from`
  uint32_t repeat_from;
};

constexpr int kSignalOff = 98, kToneCount = 99;  // of the public API; what follows is for the countries below
constexpr int kFirstCallTone = 16, kLastCallTone = 23;

inline constexpr Tone kTones[] = {
    {{{kForever, {1336, 941}, 0, 0}}, kForever, 0},  // TONE_DTMF_0
    {{{kForever, {1209, 697}, 0, 0}}, kForever, 0},  // TONE_DTMF_1
    {{{kForever, {1336, 697}, 0, 0}}, kForever, 0},  // TONE_DTMF_2
    {{{kForever, {1477, 697}, 0, 0}}, kForever, 0},  // TONE_DTMF_3
    {{{kForever, {1209, 770}, 0, 0}}, kForever, 0},  // TONE_DTMF_4
    {{{kForever, {1336, 770}, 0, 0}}, kForever, 0},  // TONE_DTMF_5
    {{{kForever, {1477, 770}, 0, 0}}, kForever, 0},  // TONE_DTMF_6
    {{{kForever, {1209, 852}, 0, 0}}, kForever, 0},  // TONE_DTMF_7
    {{{kForever, {1336, 852}, 0, 0}}, kForever, 0},  // TONE_DTMF_8
    {{{kForever, {1477, 852}, 0, 0}}, kForever, 0},  // TONE_DTMF_9
    {{{kForever, {1209, 941}, 0, 0}}, kForever, 0},  // TONE_DTMF_S
    {{{kForever, {1477, 941}, 0, 0}}, kForever, 0},  // TONE_DTMF_P
    {{{kForever, {1633, 697}, 0, 0}}, kForever, 0},  // TONE_DTMF_A
    {{{kForever, {1633, 770}, 0, 0}}, kForever, 0},  // TONE_DTMF_B
    {{{kForever, {1633, 852}, 0, 0}}, kForever, 0},  // TONE_DTMF_C
    {{{kForever, {1633, 941}, 0, 0}}, kForever, 0},  // TONE_DTMF_D
    {{{kForever, {425}, 0, 0}}, kForever, 0},  // TONE_SUP_DIAL
    {{{500, {425}, 0, 0}, {500, {}, 0, 0}}, kForever, 0},  // TONE_SUP_BUSY
    {{{200, {425}, 0, 0}, {200, {}, 0, 0}}, kForever, 0},  // TONE_SUP_CONGESTION
    {{{200, {425}, 0, 0}}, 0, 0},  // TONE_SUP_RADIO_ACK
    {{{200, {425}, 0, 0}, {200, {}, 0, 0}}, 2, 0},  // TONE_SUP_RADIO_NOTAVAIL
    {{{330, {950, 1400, 1800}, 0, 0}, {1000, {}, 0, 0}}, kForever, 0},  // TONE_SUP_ERROR
    {{{200, {425}, 0, 0}, {600, {}, 0, 0}, {200, {425}, 0, 0}, {3000, {}, 0, 0}}, kForever, 0},  // TONE_SUP_CALL_WAITING
    {{{1000, {425}, 0, 0}, {4000, {}, 0, 0}}, kForever, 0},  // TONE_SUP_RINGTONE
    {{{40, {400, 1200}, 0, 0}}, 0, 0},  // TONE_PROP_BEEP
    {{{100, {1200}, 0, 0}, {100, {}, 0, 0}}, 1, 0},  // TONE_PROP_ACK
    {{{400, {300, 400, 500}, 0, 0}}, 0, 0},  // TONE_PROP_NACK
    {{{200, {400, 1200}, 0, 0}}, 0, 0},  // TONE_PROP_PROMPT
    {{{40, {400, 1200}, 0, 0}, {200, {}, 0, 0}, {40, {400, 1200}, 0, 0}}, 0, 0},  // TONE_PROP_BEEP2
    {{{250, {440}, 0, 0}, {250, {620}, 0, 0}}, kForever, 0},  // TONE_SUP_INTERCEPT
    {{{250, {440}, 0, 0}, {250, {620}, 0, 0}}, 7, 0},  // TONE_SUP_INTERCEPT_ABBREV
    {{{250, {480, 620}, 0, 0}, {250, {}, 0, 0}}, 7, 0},  // TONE_SUP_CONGESTION_ABBREV
    {{{100, {350, 440}, 0, 0}, {100, {}, 0, 0}}, 2, 0},  // TONE_SUP_CONFIRM
    {{{100, {480}, 0, 0}, {100, {}, 0, 0}}, 3, 0},  // TONE_SUP_PIP
    {{{kForever, {425}, 0, 0}}, kForever, 0},  // TONE_CDMA_DIAL_TONE_LITE
    {{{2000, {440, 480}, 0, 0}, {4000, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_NETWORK_USA_RINGBACK
    {{{250, {440}, 0, 0}, {250, {620}, 0, 0}}, kForever, 0},  // TONE_CDMA_INTERCEPT
    {{{250, {440}, 0, 0}, {250, {620}, 0, 0}}, 0, 0},  // TONE_CDMA_ABBR_INTERCEPT
    {{{250, {480, 620}, 0, 0}, {250, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_REORDER
    {{{250, {480, 620}, 0, 0}, {250, {}, 0, 0}}, 7, 0},  // TONE_CDMA_ABBR_REORDER
    {{{500, {480, 620}, 0, 0}, {500, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_NETWORK_BUSY
    {{{100, {350, 440}, 0, 0}, {100, {}, 0, 0}}, 2, 0},  // TONE_CDMA_CONFIRM
    {{{500, {660, 1000}, 0, 0}}, 0, 0},  // TONE_CDMA_ANSWER
    {{{300, {440}, 0, 0}}, 0, 0},  // TONE_CDMA_NETWORK_CALLWAITING
    {{{100, {480}, 0, 0}, {100, {}, 0, 0}}, 3, 0},  // TONE_CDMA_PIP
    // TONE_CDMA_CALL_SIGNAL_ISDN_NORMAL
    {{{32, {2091}, 0, 0}, {64, {2556}, 19, 0}, {32, {2091}, 0, 0}, {48, {2556}, 0, 0}, {4000, {}, 0, 0}}, 0, 0},
    // TONE_CDMA_CALL_SIGNAL_ISDN_INTERGROUP
    {{{32, {2091}, 0, 0}, {64, {2556}, 7, 0}, {32, {2091}, 0, 0}, {400, {}, 0, 0}, {32, {2091}, 0, 0}, {64, {2556}, 7, 4},
      {32, {2091}, 0, 0}, {4000, {}, 0, 0}}, 0, 0},
    // TONE_CDMA_CALL_SIGNAL_ISDN_SP_PRI
    {{{32, {2091}, 0, 0}, {64, {2556}, 3, 0}, {16, {2091}, 0, 0}, {200, {}, 0, 0}, {32, {2091}, 0, 0}, {64, {2556}, 3, 4},
      {16, {2091}, 0, 0}, {200, {}, 0, 0}}, 0, 0},
    {{}, 0, 0},  // TONE_CDMA_CALL_SIGNAL_ISDN_PAT3
    {{{32, {2091}, 0, 0}, {64, {2556}, 4, 0}, {20, {2091}, 0, 0}}, 0, 0},  // TONE_CDMA_CALL_SIGNAL_ISDN_PING_RING
    {{}, 0, 0},  // TONE_CDMA_CALL_SIGNAL_ISDN_PAT5
    {{}, 0, 0},  // TONE_CDMA_CALL_SIGNAL_ISDN_PAT6
    {{}, 0, 0},  // TONE_CDMA_CALL_SIGNAL_ISDN_PAT7
    {{{25, {3700}, 0, 0}, {25, {4000}, 39, 0}, {4000, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_HIGH_L
    {{{25, {2600}, 0, 0}, {25, {2900}, 39, 0}, {4000, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_MED_L
    {{{25, {1300}, 0, 0}, {25, {1450}, 39, 0}, {4000, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_LOW_L
    {{{25, {3700}, 0, 0}, {25, {4000}, 15, 0}, {400, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_HIGH_SS
    {{{25, {2600}, 0, 0}, {25, {2900}, 15, 0}, {400, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_MED_SS
    {{{25, {1300}, 0, 0}, {25, {1450}, 15, 0}, {400, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_LOW_SS
    // TONE_CDMA_HIGH_SSL
    {{{25, {3700}, 0, 0}, {25, {4000}, 7, 0}, {200, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 7, 3}, {200, {}, 0, 0},
      {25, {3700}, 0, 0}, {25, {4000}, 15, 6}, {4000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_SSL
    {{{25, {2600}, 0, 0}, {25, {2900}, 7, 0}, {200, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 7, 3}, {200, {}, 0, 0},
      {25, {2600}, 0, 0}, {25, {2900}, 15, 6}, {4000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_SSL
    {{{25, {1300}, 0, 0}, {25, {1450}, 7, 0}, {200, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 7, 3}, {200, {}, 0, 0},
      {25, {1300}, 0, 0}, {25, {1450}, 15, 6}, {4000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_HIGH_SS_2
    {{{25, {3700}, 0, 0}, {25, {4000}, 19, 0}, {1000, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 19, 3},
      {3000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_SS_2
    {{{25, {2600}, 0, 0}, {25, {2900}, 19, 0}, {1000, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 19, 3},
      {3000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_SS_2
    {{{25, {1300}, 0, 0}, {25, {1450}, 19, 0}, {1000, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 19, 3},
      {3000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_HIGH_SLS
    {{{25, {3700}, 0, 0}, {25, {4000}, 9, 0}, {500, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 19, 3}, {500, {}, 0, 0},
      {25, {3700}, 0, 0}, {25, {4000}, 9, 6}, {3000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_SLS
    {{{25, {2600}, 0, 0}, {25, {2900}, 9, 0}, {500, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 19, 3}, {500, {}, 0, 0},
      {25, {2600}, 0, 0}, {25, {2900}, 9, 6}, {3000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_SLS
    {{{25, {1300}, 0, 0}, {25, {1450}, 9, 0}, {500, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 19, 3}, {500, {}, 0, 0},
      {25, {1300}, 0, 0}, {25, {1450}, 9, 6}, {3000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_HIGH_S_X4
    {{{25, {3700}, 0, 0}, {25, {4000}, 9, 0}, {500, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 9, 3}, {500, {}, 0, 0},
      {25, {3700}, 0, 0}, {25, {4000}, 9, 6}, {500, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 9, 9},
      {2500, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_S_X4
    {{{25, {2600}, 0, 0}, {25, {2900}, 9, 0}, {500, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 9, 3}, {500, {}, 0, 0},
      {25, {2600}, 0, 0}, {25, {2900}, 9, 6}, {500, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 9, 9},
      {2500, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_S_X4
    {{{25, {1300}, 0, 0}, {25, {1450}, 9, 0}, {500, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 9, 3}, {500, {}, 0, 0},
      {25, {1300}, 0, 0}, {25, {1450}, 9, 6}, {500, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 9, 9},
      {2500, {}, 0, 0}}, kForever, 0},
    {{{25, {3700}, 0, 0}, {25, {4000}, 19, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_HIGH_PBX_L
    {{{25, {2600}, 0, 0}, {25, {2900}, 19, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_MED_PBX_L
    {{{25, {1300}, 0, 0}, {25, {1450}, 19, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_LOW_PBX_L
    // TONE_CDMA_HIGH_PBX_SS
    {{{25, {3700}, 0, 0}, {25, {4000}, 7, 0}, {200, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 7, 3},
      {2000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_PBX_SS
    {{{25, {2600}, 0, 0}, {25, {2900}, 7, 0}, {200, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 7, 3},
      {2000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_PBX_SS
    {{{25, {1300}, 0, 0}, {25, {1450}, 7, 0}, {200, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 7, 3},
      {2000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_HIGH_PBX_SSL
    {{{25, {3700}, 0, 0}, {25, {4000}, 7, 0}, {200, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 7, 3}, {200, {}, 0, 0},
      {25, {3700}, 0, 0}, {25, {4000}, 15, 6}, {1000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_PBX_SSL
    {{{25, {2600}, 0, 0}, {25, {2900}, 7, 0}, {200, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 7, 3}, {200, {}, 0, 0},
      {25, {2600}, 0, 0}, {25, {2900}, 15, 6}, {1000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_PBX_SSL
    {{{25, {1300}, 0, 0}, {25, {1450}, 7, 0}, {200, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 7, 3}, {200, {}, 0, 0},
      {25, {1300}, 0, 0}, {25, {1450}, 15, 6}, {1000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_HIGH_PBX_SLS
    {{{25, {3700}, 0, 0}, {25, {4000}, 7, 0}, {200, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 15, 3}, {200, {}, 0, 0},
      {25, {3700}, 0, 0}, {25, {4000}, 7, 6}, {1000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_PBX_SLS
    {{{25, {2600}, 0, 0}, {25, {2900}, 7, 0}, {200, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 15, 3}, {200, {}, 0, 0},
      {25, {2600}, 0, 0}, {25, {2900}, 7, 6}, {1000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_PBX_SLS
    {{{25, {1300}, 0, 0}, {25, {1450}, 7, 0}, {200, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 15, 3}, {200, {}, 0, 0},
      {25, {1300}, 0, 0}, {25, {1450}, 7, 6}, {1000, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_HIGH_PBX_S_X4
    {{{25, {3700}, 0, 0}, {25, {4000}, 7, 0}, {200, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 7, 3}, {200, {}, 0, 0},
      {25, {3700}, 0, 0}, {25, {4000}, 7, 6}, {200, {}, 0, 0}, {25, {3700}, 0, 0}, {25, {4000}, 7, 9},
      {800, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_MED_PBX_S_X4
    {{{25, {2600}, 0, 0}, {25, {2900}, 7, 0}, {200, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 7, 3}, {200, {}, 0, 0},
      {25, {2600}, 0, 0}, {25, {2900}, 7, 6}, {200, {}, 0, 0}, {25, {2600}, 0, 0}, {25, {2900}, 7, 9},
      {800, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_LOW_PBX_S_X4
    {{{25, {1300}, 0, 0}, {25, {1450}, 7, 0}, {200, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 7, 3}, {200, {}, 0, 0},
      {25, {1300}, 0, 0}, {25, {1450}, 7, 6}, {200, {}, 0, 0}, {25, {1300}, 0, 0}, {25, {1450}, 7, 9},
      {800, {}, 0, 0}}, kForever, 0},
    // TONE_CDMA_ALERT_NETWORK_LITE
    {{{62, {1109}, 0, 0}, {62, {784}, 0, 0}, {62, {740}, 0, 0}, {62, {622}, 0, 0}, {62, {1109}, 0, 0}}, 0, 0},
    {{{62, {1245}, 0, 0}, {62, {659}, 2, 0}, {62, {1245}, 0, 0}}, 0, 0},  // TONE_CDMA_ALERT_AUTOREDIAL_LITE
    {{{400, {1150, 770}, 0, 0}}, 0, 0},  // TONE_CDMA_ONE_MIN_BEEP
    {{{120, {941, 1477}, 0, 0}}, 0, 0},  // TONE_CDMA_KEYPAD_VOLUME_KEY_LITE
    {{{375, {587}, 0, 0}, {125, {1175}, 0, 0}}, 0, 0},  // TONE_CDMA_PRESSHOLDKEY_LITE
    // TONE_CDMA_ALERT_INCALL_LITE
    {{{62, {587}, 0, 0}, {62, {784}, 0, 0}, {62, {831}, 0, 0}, {62, {784}, 0, 0}, {62, {1109}, 0, 0}, {62, {784}, 0, 0},
      {62, {831}, 0, 0}, {62, {784}, 0, 0}}, 0, 0},
    {{{125, {941}, 0, 0}, {10, {}, 2, 0}, {4990, {}, 0, 0}}, kForever, 0},  // TONE_CDMA_EMERGENCY_RINGBACK
    {{{125, {1319}, 0, 0}, {125, {}, 0, 0}}, 2, 0},  // TONE_CDMA_ALERT_CALL_GUARD
    {{{125, {1047}, 0, 0}, {125, {370}, 0, 0}}, 0, 0},  // TONE_CDMA_SOFT_ERROR_LITE
    {{{125, {1480}, 0, 0}, {125, {1397}, 0, 0}, {125, {784}, 0, 0}}, 0, 0},  // TONE_CDMA_CALLDROP_LITE
    {{{500, {425}, 0, 0}, {500, {}, 0, 0}}, 0, 0},  // TONE_CDMA_NETWORK_BUSY_ONE_SHOT
    {{{400, {1150, 770}, 0, 0}}, 0, 0},  // TONE_CDMA_ABBR_ALERT
    {{}, 0, 0},  // TONE_CDMA_SIGNAL_OFF
    {{{kForever, {350, 440}, 0, 0}}, kForever, 0},  // TONE_ANSI_DIAL
    {{{500, {480, 620}, 0, 0}, {500, {}, 0, 0}}, kForever, 0},  // TONE_ANSI_BUSY
    {{{250, {480, 620}, 0, 0}, {250, {}, 0, 0}}, kForever, 0},  // TONE_ANSI_CONGESTION
    // TONE_ANSI_CALL_WAITING
    {{{300, {440}, 0, 0}, {9700, {}, 0, 0}, {100, {440}, 0, 0}, {100, {}, 0, 0}, {100, {440}, 0, 0}}, kForever, 1},
    {{{2000, {440, 480}, 0, 0}, {4000, {}, 0, 0}}, kForever, 0},  // TONE_ANSI_RINGTONE
    {{{kForever, {400}, 0, 0}}, kForever, 0},  // TONE_JAPAN_DIAL
    {{{500, {400}, 0, 0}, {500, {}, 0, 0}}, kForever, 0},  // TONE_JAPAN_BUSY
    {{{1000, {400}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_JAPAN_RADIO_ACK
    {{{1000, {400}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_JAPAN_RINGTONE
    {{{375, {400}, 0, 0}, {375, {}, 0, 0}}, kForever, 0},  // TONE_GB_BUSY
    {{{400, {400}, 0, 0}, {350, {}, 0, 0}, {225, {400}, 0, 0}, {525, {}, 0, 0}}, kForever, 0},  // TONE_GB_CONGESTION
    {{{400, {400, 450}, 0, 0}, {200, {}, 0, 0}, {400, {400, 450}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_GB_RINGTONE
    {{{kForever, {400, 425, 450}, 0, 0}}, kForever, 0},  // TONE_AUSTRALIA_DIAL
    // TONE_AUSTRALIA_RINGTONE
    {{{400, {400, 450}, 0, 0}, {200, {}, 0, 0}, {400, {400, 450}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},
    {{{375, {425}, 0, 0}, {375, {}, 0, 0}}, kForever, 0},  // TONE_AUSTRALIA_BUSY
    {{{200, {425}, 0, 0}, {200, {}, 0, 0}, {200, {425}, 0, 0}, {4400, {}, 0, 0}}, kForever, 0},  // TONE_AUSTRALIA_CALL_WAITING
    {{{375, {425}, 0, 0}, {375, {}, 0, 0}}, kForever, 0},  // TONE_AUSTRALIA_CONGESTION
    {{{750, {425}, 0, 0}, {750, {}, 0, 0}}, kForever, 0},  // TONE_SG_BUSY
    // TONE_SG_RINGTONE
    {{{400, {401, 425, 449}, 0, 0}, {200, {}, 0, 0}, {400, {401, 425, 449}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},
    {{{500, {480, 620}, 0, 0}, {500, {}, 0, 0}}, kForever, 0},  // TONE_HK_BUSY
    {{{400, {440, 480}, 0, 0}, {200, {}, 0, 0}, {400, {440, 480}, 0, 0}, {3000, {}, 0, 0}}, kForever, 0},  // TONE_HK_RINGTONE
    {{{400, {400, 450}, 0, 0}, {200, {}, 0, 0}, {400, {400, 450}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_IE_RINGTONE
    {{{180, {425}, 0, 0}, {200, {}, 0, 0}, {200, {425}, 0, 0}, {4500, {}, 0, 0}}, kForever, 0},  // TONE_IE_CALL_WAITING
    {{{kForever, {375, 400, 425}, 0, 0}}, kForever, 0},  // TONE_INDIA_DIAL
    {{{750, {400}, 0, 0}, {750, {}, 0, 0}}, kForever, 0},  // TONE_INDIA_BUSY
    {{{250, {400}, 0, 0}, {250, {}, 0, 0}}, kForever, 0},  // TONE_INDIA_CONGESTION
    {{{200, {400}, 0, 0}, {100, {}, 0, 0}, {200, {400}, 0, 0}, {7500, {}, 0, 0}}, kForever, 0},  // TONE_INDIA_CALL_WAITING
    // TONE_INDIA_RINGTONE
    {{{400, {375, 400, 425}, 0, 0}, {200, {}, 0, 0}, {400, {375, 400, 425}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},
    {{{1000, {440, 480}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_TW_RINGTONE
    {{{200, {400}, 0, 0}, {3000, {}, 0, 0}}, 3, 0},  // TONE_NZ_CALL_WAITING
    {{{500, {425}, 0, 0}, {250, {}, 0, 0}}, kForever, 0},  // TONE_MY_CONGESTION
    {{{400, {425}, 0, 0}, {200, {}, 0, 0}, {400, {425}, 0, 0}, {2000, {}, 0, 0}}, kForever, 0},  // TONE_MY_RINGTONE
};

// What the call tones become in each country, in this order; elsewhere (CEPT) they stay themselves.
inline constexpr const char* kCountries[] = {"us", "jp", "gb", "au", "sg", "hk", "ie", "in", "tw", "nz", "my"};
inline constexpr uint8_t kCallTones[11][8] = {
    {99, 100, 101, 19, 20, 21, 102, 103},
    {104, 105, 18, 106, 20, 21, 22, 107},
    {99, 108, 109, 19, 20, 21, 22, 110},
    {111, 113, 115, 19, 20, 21, 114, 112},
    {16, 116, 18, 19, 20, 21, 22, 117},
    {16, 118, 18, 19, 20, 21, 22, 119},
    {16, 17, 18, 19, 20, 21, 121, 120},
    {122, 123, 124, 19, 20, 21, 125, 126},
    {16, 17, 18, 19, 20, 21, 22, 127},
    {104, 105, 18, 19, 20, 21, 128, 110},
    {16, 17, 129, 19, 20, 21, 22, 130},
};

}  // namespace aa::tone_tables

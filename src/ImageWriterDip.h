// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriterDip — the ImageWriter II's two DIP switch banks, as bits, with
// the factory settings and what each switch decides at power-on. Applied by
// `ImageWriter::applyDipDefaults` (ImageWriter_Panel.cpp).
//
// [B] ImageWriter II Technical Reference (Apple, 1985) ch. 2, Table 2-1 pp.
// 22-23 and Table A-3 pp. 136-137 (OCR, cross-read against each other and
// against the Owner's Manual Table C-2):
//   SW1-1..1-3  language: American (all open), Italian, Danish, British,
//               German, Swedish, French, Spanish — 1-1 is the low bit
//   SW1-4       form length: open 11 in, closed 12 in
//   SW1-5       perforation skip: open inactive, closed active
//   SW1-6/1-7   pitch: open/open 10 cpi (Pica), closed/open 12 cpi (Elite),
//               open/closed 17 cpi (Ultracondensed), closed/closed 160 dpi
//               (Elite proportional)
//   SW1-8       line feed after CR: open no, closed yes
//   SW2-1/2-2   rate: open/open 300, closed/open 1200, open/closed 2400,
//               closed/closed 9600 baud
//   SW2-3       protocol: open hardware handshake, closed XON/XOFF
//   SW2-4       option card: open disabled, closed enabled
//   SW2-5/2-6   hammer-fire timing, factory-set ("Do not change")
// Factory (U.S.): 1-6 closed, everything else in SW1 open; 2-1 and 2-2
// closed (9600), 2-3 and 2-4 open — "a self-test printout of
// DIPSW1(00000100) DIPSW2(1100) is standard with no option cards installed"
// (p. 21), switches written 1-1 first.
// p. 21: "Be sure to turn the power off before adjusting the switches";
// p. 24: "the functions controlled by DIP switch assembly 2 can be changed
// only by turning off the printer and resetting the switch"; p. 26: "be
// sure these switches are set the way you want them before you turn the
// printer on" — the printer reads them at power-on, so POM2 latches them
// there (`ImageWriter::setDip` takes effect at the next power-on).

#ifndef POM2_IMAGEWRITER_DIP_H
#define POM2_IMAGEWRITER_DIP_H

#include <cstdint>
#include <string>

namespace pom2 {

struct ImageWriterDip {
    /// Bit n set = switch (n+1) CLOSED (on). SW2 uses bits 0-3; 2-5 / 2-6
    /// are the factory's hammer timing and are not modelled.
    static constexpr uint8_t kFactorySw1 = 0x20;   // 1-6 closed: Elite
    static constexpr uint8_t kFactorySw2 = 0x03;   // 2-1 + 2-2 closed: 9600 baud

    uint8_t sw1 = kFactorySw1;
    uint8_t sw2 = kFactorySw2;

    /// From stored bits, masked to the switches that exist (SW1-8 is the
    /// host's AutoFeed setting, SW2-5/2-6 not modelled).
    static ImageWriterDip fromBits(int sw1Bits, int sw2Bits)
    {
        ImageWriterDip d;
        d.sw1 = static_cast<uint8_t>(sw1Bits & 0x7F);
        d.sw2 = static_cast<uint8_t>(sw2Bits & 0x0F);
        return d;
    }

    enum class Pitch : uint8_t { Pica = 0, Elite, Ultracondensed, EliteProportional };

    /// 0 American … 7 Spanish, the order of software switches A-1..A-3.
    int   language()   const { return sw1 & 0x07; }
    bool  form12()     const { return (sw1 & 0x08) != 0; }
    bool  perfSkip()   const { return (sw1 & 0x10) != 0; }
    Pitch pitch()      const { return static_cast<Pitch>((sw1 >> 5) & 0x03); }
    /// SW1-8. In POM2 the host's `AutoFeed` setting stands in for it (Auto,
    /// On = closed, Off = open), so this bit is not stored by the panel.
    bool  lfAfterCr()  const { return (sw1 & 0x80) != 0; }
    int   baud()       const
    {
        static constexpr int kRates[4] = { 300, 1200, 2400, 9600 };
        return kRates[sw2 & 0x03];
    }
    bool  xonXoff()    const { return (sw2 & 0x04) != 0; }
    bool  optionCard() const { return (sw2 & 0x08) != 0; }

    /// The self-test's line, switches 1-1 … 1-8 then 2-1 … 2-4, 1 = closed.
    std::string selfTestLine() const
    {
        std::string s = "DIPSW1(";
        for (int i = 0; i < 8; ++i) s += (sw1 >> i) & 1 ? '1' : '0';
        s += ") DIPSW2(";
        for (int i = 0; i < 4; ++i) s += (sw2 >> i) & 1 ? '1' : '0';
        return s + ")";
    }
};

} // namespace pom2

#endif // POM2_IMAGEWRITER_DIP_H

// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

// A string as a physical model: plucked (guitars, basses, pizzicato) or bowed (violin to double bass), with a pickup or a body. Plain C++20.
//
// Plucked: one delay loop as long as the period. A string pulled aside at a point and let go pushes on the bridge with a rectangle as long as that
// point's share of the period, so that rectangle is what goes in: the partials that have a node there are missing, as on the instrument. The loop
// loses more of the highs than of the lows on every pass, and four allpass stages make the upper partials of a stiff string a little sharp.
//
// Bowed: the string is cut in two at the bow. The two waves that arrive there give the string's speed; the bow drags it along while the
// difference is small (it sticks) and hardly holds it when it is large (it slips), and that alternation is the tone.
//
// Nothing is allocated after prepare().
namespace selene
{
enum class StringType { off = 0, nylon, steel, electric, electricBass, uprightBass, violin, viola, cello, doubleBass, pizzicato };
inline constexpr int kNumStringTypes = 11;

// How the string is played. A guitar has no bow to hold a note with: there longNote is a plectrum and plucked the fingers (isFretted). `keys`: the low keys choose among the others (kFirstPlayKey and up, one each).
enum class StringPlay { longNote = 0, shortNote, tremolo, plucked, muted, harmonic, bend, vibrato, keys };
inline constexpr int kNumPlays = 8, kFirstPlayKey = 12; // C0 to G0, below the lowest string of any instrument here

struct StringParams
{
    StringType type = StringType::off;
    float position = 0.14f; // 0.02..0.5: where it is plucked, as a share of the string from the bridge; a bow moves over 12 to 25 % with it
    float touch = 0.50f;    // 0..1: finger to plectrum; for a bow, how hard it presses
    float ring = 0.50f;     // 0..1: how long the string rings (a quarter to four times the instrument's own time)
    float body = 0.60f;     // 0..1: the body, or the cabinet of the electric ones
    StringPlay play = StringPlay::longNote;
};

struct BodyMode { double hz, q, gain; };

struct StringSpec
{
    bool bowed;
    double ringLow, ringHigh;     // seconds to -60 dB at the fundamental and at 4 kHz, for a note at `centre`
    double centre;                // Hz: a note above it rings shorter, one below longer
    double stiffness;             // partial n is sharp by the factor sqrt (1 + stiffness n^2)
    double pickup;                // 0, or where the pickup is, as a share of the string from the bridge
    double soft, hard;            // Hz: where the pluck's spectrum ends at touch 0 and 1
    double level;                 // brings the instruments to one loudness
    std::array<BodyMode, 6> body; // the strongest resonances of an instrument of that size, rounded: a body in general, not one that was measured
};

inline const StringSpec& specOf (StringType type) noexcept
{
    static constexpr StringSpec none { false, 1.0, 1.0, 220.0, 0.0, 0.0, 1000.0, 4000.0, 1.0, {} };
    static constexpr StringSpec nylon { false, 3.44, 0.724, 196.0, 2.0e-5, 0.0, 1520.0, 10600.0, 1.0, { { { 98.0, 18.0, 1.1 }, { 204.0, 24.0, 1.3 }, { 372.0, 24.0, 0.8 }, { 560.0, 18.0, 0.5 }, { 980.0, 9.0, 0.4 }, { 2300.0, 3.0, 0.35 } } } };
    static constexpr StringSpec steel { false, 4.16, 1.73, 196.0, 9.0e-5, 0.0, 3340.0, 17500.0, 0.55, { { { 106.0, 18.0, 1.1 }, { 196.0, 24.0, 1.2 }, { 384.0, 24.0, 0.8 }, { 620.0, 16.0, 0.25 }, { 1150.0, 7.0, 0.4 }, { 3300.0, 2.5, 0.6 } } } };
    static constexpr StringSpec electric { false, 9.0, 2.0, 196.0, 7.0e-5, 0.23, 2400.0, 15000.0, 0.67, { { { 110.0, 1.6, 0.5 }, { 380.0, 1.2, 0.2 }, { 2600.0, 1.4, 1.5 }, { 3900.0, 2.5, 0.9 }, {}, {} } } };
    static constexpr StringSpec electricBass { false, 8.0, 0.35, 73.4, 1.0e-4, 0.17, 700.0, 6000.0, 1.0, { { { 75.0, 1.4, 0.7 }, { 250.0, 1.2, 0.2 }, { 900.0, 1.4, 0.4 }, { 2400.0, 1.8, 0.4 }, {}, {} } } };
    static constexpr StringSpec uprightBass { false, 2.0, 0.09, 65.4, 4.0e-5, 0.0, 450.0, 3200.0, 1.0, { { { 62.0, 8.0, 0.9 }, { 101.0, 10.0, 0.9 }, { 172.0, 12.0, 0.6 }, { 270.0, 10.0, 0.5 }, { 520.0, 6.0, 0.4 }, { 1200.0, 3.0, 0.3 } } } };
    static constexpr StringSpec violin { true, 0.55, 0.12, 440.0, 0.0, 0.0, 0.0, 0.0, 1.09, { { { 275.0, 12.0, 0.9 }, { 462.0, 16.0, 1.0 }, { 548.0, 18.0, 1.0 }, { 900.0, 3.0, 1.1 }, { 2500.0, 2.2, 0.6 }, { 4000.0, 3.0, 0.7 } } } };
    static constexpr StringSpec viola { true, 0.65, 0.11, 294.0, 0.0, 0.0, 0.0, 0.0, 1.08, { { { 222.0, 12.0, 0.9 }, { 368.0, 15.0, 1.0 }, { 440.0, 16.0, 0.9 }, { 690.0, 3.0, 1.1 }, { 2000.0, 2.2, 0.8 }, { 3200.0, 3.0, 0.5 } } } };
    static constexpr StringSpec cello { true, 0.9, 0.10, 131.0, 0.0, 0.0, 0.0, 0.0, 1.04, { { { 98.0, 11.0, 0.9 }, { 176.0, 14.0, 1.0 }, { 203.0, 15.0, 0.9 }, { 300.0, 3.0, 1.3 }, { 800.0, 2.5, 0.9 }, { 2200.0, 3.0, 0.6 } } } };
    static constexpr StringSpec doubleBass { true, 1.3, 0.08, 65.4, 0.0, 0.0, 0.0, 0.0, 1.0, { { { 62.0, 9.0, 0.9 }, { 99.0, 12.0, 1.0 }, { 128.0, 13.0, 0.8 }, { 190.0, 3.0, 1.2 }, { 720.0, 2.5, 0.8 }, { 1500.0, 3.0, 0.5 } } } };
    static constexpr StringSpec pizzicato { false, 0.55, 0.05, 330.0, 2.0e-5, 0.0, 700.0, 4500.0, 1.0, { { { 275.0, 10.0, 0.9 }, { 462.0, 13.0, 0.9 }, { 548.0, 14.0, 0.8 }, { 1050.0, 7.0, 0.5 }, { 2500.0, 2.5, 0.5 }, {} } } };
    switch (type)
    {
        case StringType::nylon: return nylon;
        case StringType::steel: return steel;
        case StringType::electric: return electric;
        case StringType::electricBass: return electricBass;
        case StringType::uprightBass: return uprightBass;
        case StringType::violin: return violin;
        case StringType::viola: return viola;
        case StringType::cello: return cello;
        case StringType::doubleBass: return doubleBass;
        case StringType::pizzicato: return pizzicato;
        case StringType::off: break;
    }
    return none;
}

// A bowed instrument whose string is plucked: its own size of body, and a gut-like string that stops soon.
inline StringSpec plucksOf (StringType type, double low, double high, double soft, double hard, double level) noexcept
{
    StringSpec p = specOf (type);
    p.bowed = false;
    p.ringLow = low;
    p.ringHigh = high;
    p.stiffness = 2.0e-5;
    p.soft = soft;
    p.hard = hard;
    p.level = level;
    return p;
}

// Made when the plugin is loaded: made at the first note, they would take a lock on the audio thread.
inline const std::array<StringSpec, 4> kPluckedSpecs { plucksOf (StringType::violin, 0.7, 0.07, 800.0, 5000.0, 1.8), plucksOf (StringType::viola, 0.9, 0.08, 650.0, 4200.0, 1.4),
                                                       plucksOf (StringType::cello, 1.6, 0.10, 500.0, 3600.0, 1.0), plucksOf (StringType::doubleBass, 2.4, 0.10, 400.0, 3000.0, 0.8) };

inline const StringSpec& pluckedSpecOf (StringType type) noexcept
{
    const int i = (int) type - (int) StringType::violin;
    return i >= 0 && i < (int) kPluckedSpecs.size() ? kPluckedSpecs[(size_t) i] : specOf (type);
}

// The two acoustic guitars: a wooden body one hears the hand on, and a string free to swing both ways.
inline bool isGuitar (StringType type) noexcept { return type == StringType::nylon || type == StringType::steel; }

// What a guitar has besides its StringSpec. Not set by hand: a search moved them, with the pluck and the ring of the row above, until the notes of
// recorded phrases played by Selene came as near to the recording as they would. Steel: GuitarSet, eight phrases, checked on twelve others; nylon: 30 single
// notes of three guitars. Then nylon's `across` and `tap` and steel's `knock` were moved a little by hand, to keep the beating and the wood that Tests [23] and [26] ask for.
struct Hands
{
    double across, acrossLoss;       // the other way of swinging: its level, and its loss as a power of the first one's
    double pitchLow, pitchHigh;      // how much shorter a higher note rings, at the bottom and at 4 kHz
    double knock, tap, nail, shine;  // the hand on the wood, dull and duller; the plectrum's click; the top of a thin plate
    double room, small, chest, scoop;
    BodyMode hump, dip;              // the box's two broad curves, `chest` and `scoop` deep
};

inline const Hands& handsOf (StringType type) noexcept
{
    static constexpr Hands plain { 0.27, 0.6, 0.5, 0.5, 3.2, 0.0, 0.7, 0.0, 0.0, 0.0, 0.0, 0.0, {}, {} };
    static constexpr Hands nylon { 0.15, 0.578, 0.608, 0.628, 2.38, 11.5, 0.0209, 0.599, 0.139, 0.68, 4.28, 0.739, { 208.0, 1.05, 1.0 }, { 983.0, 0.345, 1.0 } };
    static constexpr Hands steel { 0.189, 0.408, 0.322, 0.628, 12.5, 20.4, 1.29, 0.0994, 0.128, 0.521, 2.66, 0.695, { 157.0, 0.985, 1.0 }, { 848.0, 0.379, 1.0 } };
    return type == StringType::nylon ? nylon : type == StringType::steel ? steel : plain;
}

inline bool isFretted (StringType type) noexcept { return isGuitar (type) || type == StringType::electric; }

// The six open strings of an acoustic guitar. Nobody plays them, but the top they are tied to shakes them, and whatever partial they share with the
// music goes on after the finger has left: a recorded guitar is hardly ever silent between two notes, 10 to 12 dB under them.
class OpenStrings
{
public:
    void prepare (double newSampleRate)
    {
        fs = newSampleRate;
        dull = 1.0 - std::exp (-6.28318530717958647692 * std::min (5000.0, 0.4 * fs) / fs);
        for (size_t i = 0; i < lines.size(); ++i)
        {
            const double period = fs / kHz[i];
            lines[i].assign ((size_t) period + 3, 0.0f);
            const double w = 6.28318530717958647692 / period, pole = 1.0 - dull;
            const double line = period - std::atan2 (pole * std::sin (w), 1.0 - pole * std::cos (w)) / w; // less the time the loss takes, to be in tune
            whole[i] = (int) line;
            part[i] = line - whole[i];
            keep[i] = std::pow (10.0, -3.0 / (kHz[i] * kRing));
        }
        clear();
    }

    void clear() noexcept
    {
        for (auto& line : lines)
            std::fill (line.begin(), line.end(), 0.0f);
        write = {};
        low = {};
        share = 0.0;
        sounding = false;
    }

    // What the open strings add to `x`. `amount` 0: none, and once they have faded they cost nothing.
    double next (double x, double amount) noexcept
    {
        share += (amount - share) / (0.02 * fs);
        if (amount <= 0.0 && share < 1.0e-4)
        {
            if (sounding)
                clear();
            return 0.0;
        }
        sounding = true;
        double sum = 0.0;
        for (size_t i = 0; i < lines.size(); ++i)
        {
            auto& line = lines[i];
            const int size = (int) line.size();
            const auto at = [&] (int back) { const int j = write[i] - back; return (double) line[(size_t) (j < 0 ? j + size : j)]; };
            const double y = at (whole[i]) * (1.0 - part[i]) + at (whole[i] + 1) * part[i];
            low[i] += dull * (y - low[i]);
            const double v = keep[i] * low[i] + (1.0 - keep[i]) * x;
            line[(size_t) write[i]] = std::fabs (v) < 1.0e-15 ? 0.0f : (float) v;
            if (++write[i] >= size)
                write[i] = 0;
            sum += low[i];
        }
        return kLevel * share * sum;
    }

private:
    static constexpr std::array<double, 6> kHz { 82.41, 110.0, 146.83, 196.0, 246.94, 329.63 };
    static constexpr double kRing = 4.88, kLevel = 0.224;
    std::array<std::vector<float>, 6> lines;
    std::array<int, 6> write {}, whole {};
    std::array<double, 6> part {}, keep {}, low {};
    double fs = 48000.0, dull = 0.5, share = 0.0;
    bool sounding = false;
};

class StringVoice
{
public:
    static constexpr double kLowestHz = 8.0; // the engine's own lowest pitch

    void prepare (double newSampleRate)
    {
        fs = std::max (newSampleRate, 8000.0);
        for (auto* line : { &loop, &bridge })
        {
            line->data.assign ((size_t) (fs / kLowestHz) + 16, 0.0f);
            line->write = 0;
        }
        hiss = std::sqrt (fs / 48000.0);
        air.assign ((size_t) (0.09 * fs) + 16, 0.0f);
        airWrite = 0;
        box.type = StringType::off; // its resonances are for the old rate
        clear();
    }

    // Each voice's bow noise is its own, and the same after every reset.
    void seed (uint32_t s) noexcept { rng = s; }

    // Silence. The lines are cleared only when they were used, so a voice without a string costs nothing.
    void clear() noexcept
    {
        if (used)
            for (auto* line : { &loop, &bridge })
                std::fill (line->data.begin(), line->data.end(), 0.0f);
        if (used)
            std::fill (air.begin(), air.end(), 0.0f);
        used = false;
        pending = false;
        type = StringType::off;
        lossState = 0.0;
        stiff = {};
        acrossLoss = knock = nail = nailLow = tap = tapLow = 0.0;
        acrossStiff = {};
        small = {};
        knockAt = knockLength = 0.0;
        pluck1 = pluck2 = 0.0;
        pluckAt = pluckLength = 0.0;
        bowSpeed = 0.0;
        body = {};
        box.clear();
        fast = slow = 0.0;
        bareLevel = wetLevel = 0.0;
        evened = 1.0;
        vibratoPhase = vibratoAge = 0.0;
        bite = rub1 = rub2 = weight = lean = shade = luck = loud = miss = spot = 0.0;
        veil1 = veil2 = tilt = tilted = under = 0.0;
        sharp = offFret = sway = swayAge = swayPhase = 0.0;
        placed = false;
        givesWay = 1.0;
        untilUpdate = 0;
        dcIn = dcOut = 0.0;
    }

    // A plectrum's stroke: the wait before it reaches this string, and whether it comes back up, lighter and thinner. Before the string sounds.
    void strum (double late, bool up) noexcept
    {
        reach = late;
        upStroke = up;
    }

    // A new note. `legato`: the string goes on sounding and the finger comes down on it (a hammer-on), or the bow goes on.
    // `newPlay` holds until the next note. `late`: seconds a player of a section of violins to basses comes in after the first.
    void trigger (double velocity, bool legato, StringPlay newPlay = StringPlay::longNote, double late = 0.0) noexcept
    {
        straight = false;
        play = newPlay == StringPlay::keys ? StringPlay::longNote : newPlay;
        if (everyNoteIsAStroke())
            legato = false;
        wait = late;
        reach = 0.0;
        upStroke = false;
        age = strokeAt = 0.0;
        pending = true;
        placed = false;
        strength = again = velocity * (legato ? 0.35 : 1.0);
        slurred = legato;
        vibratoAge = legato ? std::min (vibratoAge, 0.12) : 0.0;
        if (legato)
            givesWay = 0.0;
    }

    // The upper finger leaves the string and the lower one holds the note; nobody bends into that.
    void pullOff (double velocity) noexcept
    {
        trigger (velocity, true, play);
        straight = true;
    }

    // A player's vibrato, -1 to 1, one step a sample: it starts once the note stands and grows, and no two swings are alike. A slur goes on with it.
    double vibrato (double rateHz) noexcept
    {
        vibratoAge += 1.0 / fs;
        vibratoPhase += rateHz * (1.0 + 0.10 * std::clamp (slow, -2.0, 2.0)) / fs;
        vibratoPhase -= std::floor (vibratoPhase);
        const double grown = std::clamp ((vibratoAge - 0.10) / 0.45, 0.0, 1.0);
        return grown * grown * (3.0 - 2.0 * grown) * (1.0 + 0.18 * std::clamp (fast, -2.0, 2.0)) * std::sin (kPi2 * vibratoPhase);
    }

    // Semitones under the note: a bend strikes a whole tone low and the finger pulls the string up to it; a bow slides there sooner.
    double bend() const noexcept
    {
        if (play != StringPlay::bend || straight)
            return 0.0;
        const bool slides = specOf (type).bowed;
        const double t = std::clamp ((age - (slides ? 0.02 : 0.07)) / (slides ? 0.10 : 0.17), 0.0, 1.0);
        return 2.0 * (t * t * (3.0 - 2.0 * t) - 1.0);
    }

    // Cents of the vibrato a guitarist's or a violinist's hand makes when it is asked for, against `cents` of the LFO.
    double swing (double cents) const noexcept
    {
        if (play != StringPlay::vibrato)
            return cents;
        if (specOf (type).bowed)
            return std::max (2.0 * cents, 28.0);
        return cents + (type == StringType::nylon ? 22.0 : isGuitar (type) || type == StringType::electric ? 32.0 : 18.0);
    }

    // Cents a guitar's note is off its key, one step a sample. A plucked string is stretched, so it starts sharp and settles in a tenth of a
    // second; the finger is never quite where the fret says; and a note that is held sways. Measured on a thousand notes of five players.
    double astray() noexcept
    {
        sharp *= sharpFade;
        swayAge += 1.0 / fs;
        swayPhase += swayRate / fs;
        swayPhase -= std::floor (swayPhase);
        const double grown = play == StringPlay::vibrato ? 0.0 : std::clamp ((swayAge - 0.18) / 0.4, 0.0, 1.0);
        return sharp + offFret + sway * grown * grown * (3.0 - 2.0 * grown) * std::sin (kPi2 * swayPhase);
    }

    StringPlay playing() const noexcept { return play; }
    bool everyNoteIsAStroke() const noexcept { return play == StringPlay::shortNote || (play == StringPlay::plucked && ! isFretted (type)); }

    // The size of the body against the instrument's own: players side by side do not hold the same violin.
    void setSize (double newSize) noexcept { size = newSize; }

    // One sample at `freq` Hz. `held`: the key or the pedal is down (the bow is on the string).
    double next (double freq, const StringParams& knobs, bool held) noexcept
    {
        const StringParams p = byHand (knobs);
        const auto& own = specOf (p.type);
        const auto& spec = own.bowed && play == StringPlay::plucked ? pluckedSpecOf (p.type) : own;
        if (p.type != type)
        {
            const bool wasPending = pending, wasSounding = type != StringType::off;
            const double s = strength;
            clear();
            type = p.type;
            hands = &handsOf (type);
            strength = s;
            pending = wasPending || (wasSounding && held); // changed under a held note: the new instrument starts it again
            slurred = false;
            position = p.position;
        }
        if (type == StringType::off)
            return 0.0;
        if (double& still = own.bowed ? wait : reach; still > 0.0 && (own.bowed || ! used)) // the players of a section never start on one instant, nor do the strings of a chord
        {
            still -= 1.0 / fs;
            return 0.0;
        }
        used = true;
        wooden = isGuitar (type) || (own.bowed && ! spec.bowed);
        age += 1.0 / fs;
        if (spec.bowed && play == StringPlay::shortNote && age > kShortBow)
            held = false; // the bow leaves, the string rings on
        if (play == StringPlay::tremolo)
            nextStroke (spec.bowed, held);
        if (pending || --untilUpdate <= 0)
            update (freq, spec, own, p, held);
        const double period = fs / std::max (freq, kLowestHz);
        const double out = spec.bowed ? bowed (period, p, held) : plucked (period, spec, p);
        pending = false;

        const double amount = std::clamp ((double) p.body, 0.0, 1.0);
        double wet = 0.0;
        if (spec.bowed)
        {
            const double tone = leaned (out, spec, std::min (1.0, 1.5 * amount));
            rub1 += tapCoeff * (kRub * bowSpeed * (1.0 + 4.0 * bite) * hiss * noise() - rub1); // the hair on the string, heard through the wood
            rub2 += tapCoeff * (rub1 - rub2);
            wet = (1.0 - amount) * tone + amount * inRoom (box.next (tone + rub2));
            // A note that falls into a hole of the body is played louder: most of the difference between notes goes, slower than any vibrato.
            const double ear = 1.0 / (0.25 * fs);
            bareLevel += (out * out - bareLevel) * ear;
            wetLevel += (wet * wet - wetLevel) * ear;
            loud += (luck - loud) / (0.03 * fs);
            wet *= evened * std::exp2 (loud + kSwell * std::clamp (0.7 * slow + 0.7 * fast, -2.5, 2.5)); // the hand's own, so not evened out
        }
        else if (wooden)
        {
            const double tone = own.bowed ? out : lifted (out, amount);
            const double wood = box.next (tone + thump());
            wet = (1.0 - 0.5 * amount) * tone + amount * (isGuitar (type) ? inRoom (wood, hands->room) : wood);
            evened += (evenedTo - evened) * evenedStep;
            if (isGuitar (type)) // this pluck's own brightness
            {
                tilted += (tilt - tilted) / (0.004 * fs);
                under += underCoeff * (wet - under);
                wet = under + std::exp2 (tilted) * (wet - under);
            }
            if (type == StringType::steel) // the bright top of a thin, stiff plate under a metal string
            {
                shade += (1.0 - std::exp (-kPi2 * std::min (4500.0, 0.4 * fs) / fs)) * (wet - shade);
                wet += hands->shine * amount * (wet - shade);
            }
            if (isGuitar (type)) // the whole box pushes the air around 200 Hz, and a thin plate gives little of the nasal middle: measured, five players
                wet = kWarm * (wet + amount * (hands->chest * body[0].next (wet) - hands->scoop * body[1].next (wet)));
            wet = evened * wet + scrape();
        }
        else
        {
            double sum = 0.0;
            for (auto& r : body)
                sum += r.next (out);
            wet = (1.0 - 0.5 * amount) * out + amount * sum;
        }
        if (veil > 0.0) // the rubber on the bridge, or a finger resting on the node: the upper partials are held back
        {
            veil1 += (wet - veil1) * veil;
            veil2 += (veil1 - veil2) * veil;
            wet = veilGain * veil2;
        }
        dcOut = wet - dcIn + dcCoeff * dcOut; // a rectangle and a bow both leave an offset
        dcIn = wet;
        return dcOut * spec.level;
    }

private:
    // A circular line read between its samples with a cubic: right in pitch, and still when the length glides.
    struct Line
    {
        std::vector<float> data;
        int write = 0;

        double read (double delay) const noexcept
        {
            const int size = (int) data.size();
            const double d = std::clamp (delay, 2.0, (double) (size - 4));
            const int whole = (int) d;
            const double f = d - whole;
            const auto at = [&] (int back) { int i = write - back; if (i < 0) i += size; return (double) data[(size_t) i]; };
            const double a = at (whole - 1), b = at (whole), c = at (whole + 1), e = at (whole + 2);
            return a * (-f * (f - 1.0) * (f - 2.0) / 6.0) + b * ((f + 1.0) * (f - 1.0) * (f - 2.0) / 2.0) + c * (-(f + 1.0) * f * (f - 2.0) / 2.0) + e * ((f + 1.0) * f * (f - 1.0) / 6.0);
        }
        void push (double v) noexcept
        {
            data[(size_t) write] = std::fabs (v) < 1.0e-15 ? 0.0f : (float) v;
            if (++write >= (int) data.size())
                write = 0;
        }
    };

    struct Resonator
    {
        double a1 = 0.0, a2 = 0.0, a3 = 0.0, gain = 0.0, s1 = 0.0, s2 = 0.0;
        void set (const BodyMode& m, double fs) noexcept
        {
            if (m.hz <= 0.0) { gain = 0.0; return; }
            const double g = std::tan (3.14159265358979323846 * std::min (m.hz, 0.42 * fs) / fs), k = 1.0 / m.q;
            a1 = 1.0 / (1.0 + g * (g + k));
            a2 = g * a1;
            a3 = g * a2;
            gain = m.gain * k; // 1 at the peak times the mode's own gain
        }
        double next (double x) noexcept
        {
            if (gain <= 0.0) return 0.0;
            const double v3 = x - s2, v1 = a1 * s1 + a2 * v3, v2 = s2 + a2 * s1 + a3 * v3;
            s1 = 2.0 * v1 - s1;
            s2 = 2.0 * v2 - s2;
            return gain * v1;
        }
    };

    // The body of a bowed instrument: the strongest resonances, then a crowd of small ones above them, as a thin plate has. Between two that
    // push against each other lies a hole, so vibrato drives every partial up and down its own slope: with six smooth resonances the partials
    // stood still, and a tone whose partials stand still is a synthesizer's.
    struct Box
    {
        static constexpr size_t kModes = 40;
        std::array<double, kModes> a1 {}, a2 {}, a3 {}, gain {}, s1 {}, s2 {}, tuned {}, damp {}; // tuned: tan (pi hz / fs)
        StringType type = StringType::off;
        double size = 0.0;

        void clear() noexcept { s1 = {}; s2 = {}; }
        void set (StringType newType, double newSize, const StringSpec& spec, double fs) noexcept
        {
            if (newType == type && std::fabs (newSize - size) < 1.0e-9)
                return;
            type = newType;
            size = newSize;
            uint32_t dice = 0x9e3779b9u; // the same body every time: scattered, not random from note to note
            const auto roll = [&] { dice = dice * 1664525u + 1013904223u; return (double) (dice >> 8) / 16777216.0; };
            const double from = 1.35 * spec.body[2].hz, octaves = std::log2 ((spec.bowed ? 4.4 : newType == StringType::steel ? 6.5 : 3.6) * spec.body[4].hz / from);
            for (size_t i = 0; i < kModes; ++i)
            {
                BodyMode m {};
                if (i < spec.body.size())
                    m = spec.body[i];
                else
                {
                    m.hz = from * std::exp2 (octaves * ((double) (i - spec.body.size()) + 0.7 * roll()) / (double) (kModes - spec.body.size()));
                    m.q = 22.0 + 22.0 * roll();
                    const double hill = std::log2 (m.hz / spec.body[4].hz) / 0.9;
                    m.gain = (0.45 + (spec.bowed ? kTop : 0.25) * std::max (0.0, hill) + 0.9 * spec.body[4].gain * std::exp (-hill * hill)) * (0.6 + 0.8 * roll()) * (roll() < 0.5 ? -1.0 : 1.0);
                }
                m.hz /= size;
                const double g = std::tan (0.5 * kPi2 * std::min (m.hz, 0.42 * fs) / fs), k = 1.0 / m.q;
                tuned[i] = g;
                damp[i] = k;
                a1[i] = 1.0 / (1.0 + g * (g + k));
                a2[i] = g * a1[i];
                a3[i] = g * a2[i];
                gain[i] = m.hz < 0.42 * fs ? m.gain * k : 0.0;
            }
        }
        // How much louder or softer the body makes a tone of `hz`, with `dry` of the bare string beside `share` of the body.
        double loudnessAt (double hz, double dry, double share, double fs) const noexcept
        {
            const double w = std::tan (0.5 * kPi2 * std::min (hz, 0.42 * fs) / fs);
            double re = dry, im = 0.0;
            for (size_t i = 0; i < kModes; ++i)
            {
                const double x = w / tuned[i], a = 1.0 - x * x, b = damp[i] * x, scale = share * gain[i] * x / (a * a + b * b);
                re += scale * b;
                im += scale * a;
            }
            return std::hypot (re, im);
        }
        double next (double x) noexcept
        {
            std::array<double, kModes> v1; // two plain loops: the compiler takes several resonances at a time
            for (size_t i = 0; i < kModes; ++i)
            {
                const double v3 = x - s2[i], band = a1[i] * s1[i] + a2[i] * v3, low = s2[i] + a2[i] * s1[i] + a3[i] * v3;
                s1[i] = 2.0 * band - s1[i];
                s2[i] = 2.0 * low - s2[i];
                v1[i] = gain[i] * band;
            }
            double even = 0.0, odd = 0.0;
            for (size_t i = 0; i < kModes; i += 2)
            {
                even += v1[i];
                odd += v1[i + 1];
            }
            return even + odd;
        }
    };

    // The first echoes of the floor and the walls, up to 80 ms, too close to be heard as echoes. A string is never heard without them, and the
    // pitch swinging against its own reflections is most of what moves the partials of a recorded one (4 dB; the body alone moves them 1).
    double inRoom (double x, double share = 1.0) noexcept
    {
        static constexpr std::array<double, 9> kSeconds { 0.0071, 0.0113, 0.0178, 0.0241, 0.0334, 0.0427, 0.0539, 0.0671, 0.0797 };
        static constexpr std::array<double, 9> kGains { 0.42, -0.36, 0.38, 0.33, -0.32, 0.30, -0.28, 0.26, 0.24 };
        air[(size_t) airWrite] = std::fabs (x) < 1.0e-15 ? 0.0f : (float) x;
        double sum = x;
        for (size_t i = 0; i < kSeconds.size(); ++i)
        {
            int at = airWrite - (int) (kSeconds[i] * size * fs);
            if (at < 0)
                at += (int) air.size();
            sum += share * kGains[i] * air[(size_t) at];
        }
        if (++airWrite >= (int) air.size())
            airWrite = 0;
        return sum;
    }

    // A body gives next to nothing below its own lowest note, so the fundamentals down there are weak.
    double lifted (double x, double boxed) noexcept
    {
        for (auto& low : small)
        {
            low += smallCoeff * (x - low);
            x -= boxed * low;
        }
        return x;
    }

    // A bow that leans harder is brighter, not only louder: the upper half of the tone rises and falls with its weight and with the bite of a new
    // stroke. The friction alone moved it by less than a decibel. And in a slur the bow gives way while the finger comes down.
    double leaned (double x, const StringSpec& spec, double boxed) noexcept
    {
        const double wanted = kLean * std::clamp (weight, -2.0, 2.0) + kBright * bite;
        lean += (wanted - lean) / (0.01 * fs);
        x = lifted (x, boxed);
        shade += (1.0 - std::exp (-kPi2 * std::min (0.5 * spec.body[4].hz, 0.4 * fs) / fs)) * (x - shade);
        double y = shade + std::exp2 (lean - boxed * far) * (x - shade);
        if (givesWay < 1.0)
        {
            const double dip = std::sin (0.5 * kPi2 * std::sqrt (givesWay)); // soon gone, slowly back
            y *= 1.0 - kGive * dip * dip;
            givesWay += 1.0 / (0.16 * fs);
        }
        return y;
    }

    // Tremolo: the bow turns round 11 times a second, or the plectrum goes back and forth. No two strokes are as long or as strong.
    void nextStroke (bool bowedHere, bool held) noexcept
    {
        strokeAt += 11.0 * (1.0 + 0.10 * std::clamp (fast, -2.0, 2.0)) / fs;
        if (strokeAt < strokeLength || ! held)
            return;
        strokeAt = 0.0;
        strokeLength = 1.0 + 0.12 * noise();
        if (bowedHere)
            bite = 0.7;
        else
        {
            pending = true;
            strength = again * (0.75 + 0.2 * noise());
        }
    }

    // What the hand does to the wood when it plucks: the string's pull is let go within a few milliseconds and the top answers with its own low
    // notes, whatever the string plays. Without it a high note starts from nothing, as an oscillator does.
    double thump() noexcept
    {
        double push = 0.0;
        if (knockAt < knockLength)
        {
            push = knock * (0.5 - 0.5 * std::cos (kPi2 * knockAt / knockLength));
            knockAt += 1.0;
        }
        if (tap > 1.0e-6) // and the hand itself, a dull tap that wakes the middle of the wood
        {
            tapLow += tapCoeff * (tap * hiss * noise() - tapLow);
            push += tapLow;
            tap *= tapFade;
        }
        return push;
    }

    // The nail or the plectrum sliding off: a few milliseconds of hiss straight to the ear, with its lows taken out.
    double scrape() noexcept
    {
        if (nail < 1.0e-6)
            return 0.0;
        const double n = nail * noise();
        nail *= nailFade;
        nailLow += nailCoeff * (n - nailLow);
        return n - nailLow;
    }

    // On a guitar, a hard plectrum or the soft of a finger: TOUCH chooses within what that hand can do. PLACE stays where it was put.
    StringParams byHand (StringParams p) const noexcept
    {
        if (isFretted (p.type) && play == StringPlay::longNote)
            p.touch = 0.55f + 0.45f * p.touch;
        else if (isFretted (p.type) && play == StringPlay::plucked)
            p.touch *= 0.3f;
        return p;
    }

    static constexpr int kUpdateEvery = 32;
    static constexpr double kBowedCentre = 4.0; // the partial whose time through the loss tunes a bowed note best, from the first to the highest: measured
    static constexpr double kPi2 = 6.28318530717958647692;
    static constexpr double kQuiet = 1.0e-3; // the mean square under which the player hears nothing to even out
    static constexpr double kAcrossFlat = 1.0007;
    static constexpr double kShortBow = 0.11, kShortPluck = 0.14, kMutedPeriods = 60.0; // seconds; swings of a muted string to -60 dB
    static constexpr double kTop = 0.8, kWeight = 0.35, kBite = 0.4, kRasp = 2.0, kLean = 0.36, kBright = 0.6;
    static constexpr double kFar = 1.3, kSmall = 0.8, kRub = 0.8, kSwell = 0.18, kGive = 0.6, kLuck = 0.28, kMiss = 0.018; // octaves of level: the highs lost on the way to a listener, a note's own swells; a slur's dip; the spread of the strokes and of where the finger lands
    static constexpr double kWarm = 0.75, kPluckLuck = 0.22, kPluckEdge = 0.4, kGut = 0.45; // a guitar's body; octaves of level and of where the highs end; how much duller a plectrum is on nylon, which gives way under it
    static constexpr double kSharp = 11.0, kOffFret = 3.5, kSway = 5.0; // cents: a hard pluck's start, where the finger lands, how far a held note sways
    static constexpr double kArm = 0.12, kFinger = 0.0007, kHair = 0.06; // how far the bow's speed and the pitch wander, and how rough the hair is

    double noise() noexcept
    {
        rng = rng * 1664525u + 1013904223u;
        return (double) (int32_t) rng / 2147483648.0;
    }

    double normal() noexcept { return std::clamp (noise() + noise() + noise(), -2.0, 2.0); } // a spread of 1

    // What depends on the pitch and the knobs but need not follow them every sample: the loss of one pass, and the time its filters take at the
    // fundamental, which the delay is shortened by so the string is in tune.
    void update (double freq, const StringSpec& spec, const StringSpec& own, const StringParams& p, bool held) noexcept
    {
        // Under the bow a string as short as RING can make it does not speak: there RING only lengthens, and it shortens once the bow is lifted.
        const double ring = std::clamp ((double) p.ring, spec.bowed && held ? 0.5 : 0.0, 1.0);
        untilUpdate = kUpdateEvery;
        tapCoeff = 1.0 - std::exp (-kPi2 * (spec.bowed ? 1.8 * own.body[3].hz : 350.0) / fs);
        underCoeff = 1.0 - std::exp (-kPi2 * std::min (std::max (1800.0, 3.0 * freq), 0.4 * fs) / fs); // above the note itself
        smallCoeff = 1.0 - std::exp (-kPi2 * (own.bowed ? kSmall : hands->small) * own.body[0].hz / fs);
        if (! spec.bowed && play == StringPlay::shortNote && age > kShortPluck && age < kShortPluck + 0.05)
            untilUpdate = 4; // the string's length follows its loss in steps too small to hear
        const double f = std::clamp (freq, kLowestHz, 0.4 * fs), high = std::min (std::max (4000.0, 2.0 * f), 0.4 * fs);
        double times = std::exp2 (4.0 * (ring - 0.5)) * std::pow (spec.centre / f, hands->pitchLow);
        if (! spec.bowed && play == StringPlay::muted)
            times = std::min (times, std::max (0.10 * times, std::max (kMutedPeriods / f, 0.12) / spec.ringLow)); // the side of the hand on the bridge; fewer swings have no pitch
        else if (! spec.bowed && play == StringPlay::shortNote && age > kShortPluck)
            times *= std::pow (0.05, std::min (1.0, (age - kShortPluck) / 0.04)); // the finger comes off, over 40 ms: at once is a click
        else if (! spec.bowed && play == StringPlay::tremolo)
            times *= 0.25; // each stroke touches the string first
        else if (! spec.bowed && play == StringPlay::harmonic)
            times *= 1.6;
        veil = 0.0;
        if (play == StringPlay::muted && spec.bowed)
        {
            const double hz = 0.6 * spec.body[4].hz;
            veil = 1.0 - std::exp (-kPi2 * std::min (hz, 0.4 * fs) / fs);
            veilGain = 1.4 * std::min (2.5, std::pow (1.0 + (f / hz) * (f / hz), 0.8)); // a high note keeps its first partial, up to the top of the range
        }
        else if (play == StringPlay::harmonic)
        {
            veil = 1.0 - std::exp (-kPi2 * std::min (2.5 * f, 0.4 * fs) / fs);
            veilGain = 1.8;
        }
        // On a guitar the highs of a high note live as long as those of a middle one: measured, 100 to 200 dB a second from E4 up, not 400.
        const double highs = wooden || type == StringType::electric ? std::min (spec.ringLow, spec.ringHigh * std::pow (std::max (1.0, f / spec.centre), hands->pitchHigh)) : std::min (spec.ringLow, spec.ringHigh);
        const double low = std::pow (10.0, -3.0 / (f * spec.ringLow * times)), top = std::pow (10.0, -3.0 / (f * highs * times));
        // the one-pole low-pass whose gain at `high` is top / low of what it is at 0
        const double r2 = std::clamp ((top / low) * (top / low), 1.0e-6, 0.999999), c = std::cos (kPi2 * high / fs), b = 1.0 - r2 * c, q = 1.0 - r2;
        pole = std::clamp ((b - std::sqrt (std::max (0.0, b * b - q * q))) / q, 0.0, 0.98);
        const double w = kPi2 * f / fs, re = 1.0 - pole * std::cos (w), im = pole * std::sin (w);
        lossGain = std::min (low * std::hypot (re, im) / (1.0 - pole), 0.99999);
        filterDelay = std::atan2 (im, re) / w;
        // The bow keeps all the partials in step, and the upper ones take less time through the loss: the note settles between them.
        if (wooden || type == StringType::electric)
        {
            acrossPole = 0.8 * pole;
            const double re2 = 1.0 - acrossPole * std::cos (w), im2 = acrossPole * std::sin (w);
            acrossGain = std::min (std::pow (low, hands->acrossLoss) * std::hypot (re2, im2) / (1.0 - acrossPole), 0.99999);
            acrossDelay = std::atan2 (im2, re2) / w;
        }
        if (spec.bowed)
        {
            const double w2 = std::min (kBowedCentre * w, 2.0);
            filterDelay = std::atan2 (pole * std::sin (w2), 1.0 - pole * std::cos (w2)) / w2;
        }
        // Four allpasses with the coefficient -g delay partial n less than the first by 4 c (n w)^2 samples, c = r (r + 1)(2 r + 1) / 3 with
        // r = g / (1 - g). From the stiffness that gives c, and c gives r; so the string is as stiff at every sample rate. They may take a third
        // of the period at most, so the shortest strings are less stiff than asked.
        ap = stiffDelay = 0.0;
        if (spec.stiffness > 0.0)
        {
            const double period = fs / f, curve = spec.stiffness * period * period * period / (2.0 * 4.0 * kPi2 * kPi2);
            double x = std::max (0.5, std::cbrt (1.5 * curve));
            for (int i = 0; i < 3; ++i)
                x -= (x * x * x / 1.5 - x / 6.0 - curve) / (2.0 * x * x - 1.0 / 6.0);
            const double rr = std::min (x, period / 24.0) - 0.5;
            if (rr > 0.0)
            {
                const double g = rr / (1.0 + rr);
                ap = -g;
                stiffDelay = 4.0 * (w + 2.0 * std::atan2 (g * std::sin (w), 1.0 - g * std::cos (w))) / w;
            }
        }
        if (spec.bowed)
        {
            box.set (type, size, spec, fs);
            evened = std::clamp (std::pow ((bareLevel + kQuiet) / (wetLevel + kQuiet), 0.4), 0.4, 2.5);
            // The arm is never even: two wanders of about 1 and 7 Hz with a spread of 1, for the speed, the weight and the finger.
            const auto wander = [&] (double& state, double hz)
            {
                const double k1 = 1.0 - std::exp (-kPi2 * hz * kUpdateEvery / fs);
                state += k1 * (noise() * std::sqrt (3.0 * (2.0 - k1) / k1) - state);
            };
            biteFade = std::exp (-1.0 / (0.09 * fs));
            far = kFar + 0.10 * std::log2 (440.0 / spec.centre); // the larger the instrument, the darker: measured on a violin and a cello
            wander (slow, 1.0);
            wander (fast, 7.0);
            wander (weight, 3.0);
        }
        else if (wooden)
        {
            box.set (type, own.bowed ? size : 1.0, own, fs);
            body[0].set (hands->hump, fs);
            body[1].set (hands->dip, fs);
            if (pending)
            {
                // A note whose first partial falls into a hole of the body is played as loud as its neighbours: from what the body does to its first
                // three partials, once, when it starts, so that the string still beats and dies as it likes.
                const double share = std::clamp ((double) p.body, 0.0, 1.0), dry = 1.0 - 0.5 * share;
                double power = 0.0;
                for (int n = 1; n <= 3; ++n)
                    {
                    const double under = own.bowed ? 0.0 : hands->small * own.body[0].hz / (n * f); // what `lifted` takes
                    power += std::pow (box.loudnessAt (n * f, dry, share, fs) / (1.0 + under * under), 2.0) / (1.36 * n * n);
                }
                evenedTo = std::clamp (std::pow (power, -0.4), 0.5, 2.5);
                if (isGuitar (type)) // a high note whose own pitch lies in the box's scoop is plucked harder
                {
                    double re = 1.0, im = 0.0;
                    for (const auto& [mode, much] : { std::pair { hands->hump, hands->chest * share }, std::pair { hands->dip, -hands->scoop * share } })
                    {
                        const double x = f / mode.hz, a = 1.0 - x * x, b = x / mode.q, scale = much * b / (a * a + b * b);
                        re += scale * b;
                        im += scale * a;
                    }
                    evenedTo *= std::clamp (std::pow (std::hypot (re, im) / 1.5, -0.8), 1.0, 2.8);
                }
                evenedStep = 1.0 - std::exp (-1.0 / (0.005 * fs));
                if (! slurred)
                    evened = evenedTo;
            }
        }
        else
            for (size_t i = 0; i < body.size(); ++i)
                body[i].set (spec.body[i], fs);
        dcCoeff = std::exp (-kPi2 * 12.0 / fs);
        if (pending)
        {
            // No two plucks are alike: the same note again is 2.8 dB louder or softer on a recorded guitar and 3.6 dB brighter or duller, and
            // about half of that is meant.
            strokeLuck = 0.0;
            double sharper = upStroke ? 0.25 : 0.0;
            if (isFretted (type) && ! slurred)
            {
                if (! placed) // the finger stays where it is through a tremolo's strokes
                {
                    sharp = kSharp * strength * strength * (1.0 + 0.4 * noise());
                    sharpFade = std::exp (-1.0 / (0.05 * fs));
                    offFret = kOffFret * normal();
                    sway = kSway * std::fabs (normal());
                    swayRate = 5.0 + noise();
                    swayAge = swayPhase = 0.0;
                    placed = true;
                }
                strokeLuck = kPluckLuck * normal() - (upStroke ? 0.18 : 0.0);
                sharper += kPluckEdge * normal();
                tilt = 0.8 * sharper - (play == StringPlay::plucked ? 0.85 : type == StringType::nylon ? kGut : 0.0); // flesh takes the edge off
            }
            const bool fleshy = isFretted (type) && play == StringPlay::plucked; // soft, but never duller than the note itself
            const double edge = std::exp2 (sharper - (type == StringType::nylon && ! fleshy ? 2.0 * kGut : 0.0));
            const double touch = std::clamp ((double) p.touch, 0.0, 1.0), hz = spec.soft * std::pow (std::max (1.0, spec.hard) / std::max (1.0, spec.soft), 0.65 * touch + 0.35 * strength);
            pluckCoeff = 1.0 - std::exp (-kPi2 * std::min (fleshy ? std::max (0.27 * hz * edge, 3.0 * f) : hz * edge, 0.45 * fs) / fs);
        }
    }

    double lose (double x) noexcept
    {
        lossState = x * (1.0 - pole) + pole * lossState;
        return lossGain * lossState;
    }

    double plucked (double period, const StringSpec& spec, const StringParams& p) noexcept
    {
        if (pending)
        {
            position = std::clamp ((double) p.position, 0.02, 0.5);
            pluckAt = 0.0;
            pluckLength = period;
            // the nearer to the bridge the shorter the push: brought half way back to one loudness, as a player does
            // eleven plucks a second fall on a string that still rings a little: each is a small one
            const double small = play == StringPlay::tremolo ? 0.8 : 1.0;
            pluckGain = std::exp2 (strokeLuck) * small * (0.3 + 0.7 * strength) * 1.2 * std::pow (position * (1.0 - position) / 0.25, -0.25);
            scratch = slurred ? 0.0 : (isGuitar (type) ? 0.05 : 0.10) * strength * std::clamp ((double) p.touch, 0.0, 1.0);
            if (type == StringType::electric && ! slurred)
                position += 0.08 * noise() * std::min (position - 0.02, 0.5 - position);
            if (wooden && ! slurred)
            {
                position += 0.08 * noise() * std::min (position - 0.02, 0.5 - position); // no hand finds the same spot twice
                knockAt = 0.0;
                knockLength = 0.004 * fs;
                knock = hands->knock * small * strength;
                const bool guitar = isGuitar (type);
                const double pick = guitar && play == StringPlay::longNote ? 1.2 : guitar && play == StringPlay::plucked ? 0.25 : 1.0;
                tap = isGuitar (type) ? hands->tap * small * strength * (play == StringPlay::longNote ? 0.9 : play == StringPlay::plucked ? 1.3 : 1.0) : 0.0;
                tapFade = std::exp (-1.0 / (0.014 * fs));
                nail = pick * hands->nail * small * (type == StringType::steel ? 0.7 : isGuitar (type) ? 0.5 : 0.15) * strength * (0.4 + 0.6 * std::clamp ((double) p.touch, 0.0, 1.0));
                nailFade = std::exp (-1.0 / (0.004 * fs));
                nailCoeff = 1.0 - std::exp (-kPi2 * std::min (3000.0, 0.4 * fs) / fs);
            }
        }
        double push = 0.0;
        if (pluckAt < pluckLength)
        {
            push = pluckGain * (std::clamp (position * pluckLength - pluckAt, 0.0, 1.0) - position * std::clamp (pluckLength - pluckAt, 0.0, 1.0));
            pluckAt += 1.0;
        }
        if (scratch > 1.0e-5) // the finger or the plectrum leaving the string
        {
            push += scratch * noise();
            scratch *= std::exp (-1.0 / (0.002 * fs));
        }
        pluck1 += (push - pluck1) * pluckCoeff;
        pluck2 += (pluck1 - pluck2) * pluckCoeff;

        double x = loop.read (period - filterDelay - stiffDelay);
        if (ap < 0.0)
            for (auto& s : stiff)
            {
                const double y = ap * x + s;
                s = x - ap * y;
                x = y;
            }
        const double y = lose (x) + pluck2;
        loop.push (y);
        if (wooden)
            return y + across (period);
        if (type == StringType::electric) // the pickup hears both ways, the one across it less
            return 0.7 * (y - loop.read (spec.pickup * period + 1.0) + across (period) - hands->across * bridge.read (spec.pickup * period + 1.0));
        return spec.pickup > 0.0 ? 0.7 * (y - loop.read (spec.pickup * period + 1.0)) : y; // +1: y itself is already in the line
    }

    // The same string swinging along the top instead of against it. That way it gives the body less, so it is weaker and rings longer, and it is a
    // hair flat: each partial beats with itself and dies in two stages. A string that swings one way only dies in a straight line, as a synth does.
    double across (double period) noexcept
    {
        double x = bridge.read (period * kAcrossFlat - acrossDelay - stiffDelay);
        if (ap < 0.0)
            for (auto& s : acrossStiff)
            {
                const double y = ap * x + s;
                s = x - ap * y;
                x = y;
            }
        acrossLoss = x * (1.0 - acrossPole) + acrossPole * acrossLoss;
        const double y = acrossGain * acrossLoss + pluck2;
        bridge.push (y);
        return hands->across * y;
    }

    // The bow's speed around a turn: nearly still, then off again.
    double turning() const noexcept
    {
        const double near = std::min (strokeAt, std::max (0.0, strokeLength - strokeAt)) / 0.16;
        return 1.0 - 0.8 * std::exp (-near * near);
    }

    // The motion a good stroke settles into has one corner running round the string: both waves are ramps as high as bow speed / position, with one
    // jump a period. A string that starts from rest finds it only sometimes (else it squeals an octave up, or two corners fight), and a player
    // practises years for the first case. So it starts in that motion, quietly, and the friction carries it from there.
    void startBow (double total, double near) noexcept
    {
        const double height = bowSpeed / position, corner = std::max (3.0, 0.03 * total);
        const auto ramp = [&] (double t)
        {
            double u = t / total + 0.5;
            u -= std::floor (u);
            const double edge = u * total;   // the jump takes a few samples: a corner is never sharp
            return height * (u - 0.5 + (edge < corner ? 1.0 - edge / corner : 0.0));
        };
        for (int back = (int) total + 6; back >= 1; --back)
        {
            bridge.push (ramp (-back));
            loop.push (-ramp (-back - near));
        }
    }

    double bowed (double period, const StringParams& p, bool held) noexcept
    {
        const double smooth = 1.0 - std::exp (-1.0 / (0.02 * fs));
        // The knob runs over the part of the string where a stroke speaks on every note.
        const double wantedPlace = 0.12 + 0.13 * (std::clamp ((double) p.position, 0.02, 0.5) - 0.02) / 0.48, wantedPress = std::clamp ((double) p.touch, 0.0, 1.0), total = period * (1.0 + kFinger * fast + miss) - filterDelay;
        const auto place = [&] (double at) { return std::min (0.25, std::max (at, 4.0 / total)); }; // the shortest string needs a few samples on each side
        if (pending)
        {
            luck = kLuck * (noise() + noise()); // no two strokes are as loud, and no finger lands on the spot: it hears that, and rolls there
            if (! slurred)
                loud = luck;
            miss = kMiss * (noise() + noise());
            spot = 0.07 * miss;
            stroke = (0.10 + 0.10 * std::clamp (strength / (slurred ? 0.35 : 1.0), 0.0, 1.0)) * (play == StringPlay::shortNote ? 1.2 : 1.0);
            if (bowSpeed < 0.02)
            {
                position = place (wantedPlace);
                press = wantedPress;
                bowSpeed = 0.15 * stroke;
                bite = 1.0;
                startBow (total, std::max (2.0, position * total));
            }
        }
        // The bow's weight wanders apart from its speed, so the highs come and go by themselves; and a stroke bites first. Not its place: moved
        // under a sounding string, one setting in thirty squealed.
        const double heavy = std::clamp (weight, -2.0, 2.0);
        bite *= biteFade;
        miss += (spot - miss) / (0.06 * fs);
        position += (place (wantedPlace) - position) * smooth;
        press += (std::clamp (wantedPress + kWeight * heavy + kBite * bite, 0.0, 1.0) - press) * smooth;
        // a stroke gathers speed over 30 to 90 ms, sooner under a firm hand; lifted, the bow is gone at once
        const double arm = (1.0 + kArm * std::clamp (0.8 * slow + 0.6 * fast, -2.5, 2.5)) * (play == StringPlay::tremolo ? turning() : 1.0);
        bowSpeed += ((held ? stroke * arm : 0.0) - bowSpeed) * (1.0 - std::exp (-1.0 / ((held ? (play == StringPlay::shortNote || play == StringPlay::tremolo ? 0.008 : 0.030 - 0.020 * press) : 0.004) * fs)));

        const double near = std::max (2.0, position * total);
        const double fromBridge = -lose (bridge.read (near)), fromNut = -loop.read (std::max (2.0, total - near));
        double drag = 0.0;
        if (held)
        {
            const double slip = bowSpeed * (1.0 + kHair * (1.0 + kRasp * bite) * noise()) - (fromBridge + fromNut); // the hair is not even
            // How soon the hair lets go. The nearer to the bridge, the more force a string needs, so the range moves with the place: every setting of
            // the two knobs is one a player would use, and none is the squeal of too little or the crack of too much.
            const double grip = std::fabs (slip) / bowSpeed * position * (1.6 - 0.7 * press) + 0.75, g2 = grip * grip;
            drag = slip * std::min (0.98, 1.0 / (g2 * g2));
        }
        loop.push (fromBridge + drag);
        bridge.push (fromNut + drag);
        return 1.1 * std::sqrt (position / 0.14) * fromBridge; // louder nearer the bridge, but by half of what the string does
    }

    double fs = 48000.0, hiss = 1.0; // hiss: noise spread over a wider band is weaker in each part of it
    Line loop, bridge; // plucked: `loop` is the whole string, and `bridge` a guitar's other way of swinging; bowed: from the bow to the nut and back, and to the bridge and back
    StringType type = StringType::off;
    bool used = false, pending = false, slurred = false, placed = false;
    double strength = 0.0;
    int untilUpdate = 0;
    double pole = 0.0, lossGain = 0.99, lossState = 0.0, filterDelay = 0.0;
    double ap = 0.0, stiffDelay = 0.0;
    std::array<double, 4> stiff {}, acrossStiff {};
    std::array<double, 2> small {};
    double acrossPole = 0.0, acrossGain = 0.0, acrossDelay = 0.0, acrossLoss = 0.0;
    double knock = 0.0, knockAt = 0.0, knockLength = 0.0, tap = 0.0, tapFade = 0.0, tapCoeff = 0.0, tapLow = 0.0, nail = 0.0, nailFade = 0.0, nailCoeff = 0.0, nailLow = 0.0;
    double position = 0.14, press = 0.5, stroke = 0.15, bowSpeed = 0.0;
    double pluckAt = 0.0, pluckLength = 0.0, pluckGain = 0.0, pluckCoeff = 0.5, pluck1 = 0.0, pluck2 = 0.0, scratch = 0.0;
    std::array<Resonator, 6> body {};
    Box box;
    std::vector<float> air;
    int airWrite = 0;
    double size = 1.0, slow = 0.0, fast = 0.0, vibratoPhase = 0.0, vibratoAge = 0.0, bareLevel = 0.0, wetLevel = 0.0, evened = 1.0, evenedTo = 1.0, evenedStep = 0.0;
    StringPlay play = StringPlay::longNote;
    const Hands* hands = &handsOf (StringType::off);
    bool wooden = false, straight = false, upStroke = false;
    double age = 0.0, strokeAt = 0.0, strokeLength = 1.0, again = 0.0, veil = 0.0, veilGain = 1.0, veil1 = 0.0, veil2 = 0.0;
    double sharp = 0.0, sharpFade = 1.0, offFret = 0.0, sway = 0.0, swayRate = 5.0, swayAge = 0.0, swayPhase = 0.0;
    double reach = 0.0, strokeLuck = 0.0, tilt = 0.0, tilted = 0.0, under = 0.0, underCoeff = 0.0;
    double wait = 0.0, weight = 0.0, luck = 0.0, loud = 0.0, far = 0.0, smallCoeff = 0.0, miss = 0.0, spot = 0.0, bite = 0.0, biteFade = 0.0, lean = 0.0, shade = 0.0, rub1 = 0.0, rub2 = 0.0, givesWay = 1.0; // givesWay: 0 to 1 over a slur
    double dcIn = 0.0, dcOut = 0.0, dcCoeff = 0.998;
    uint32_t rng = 0x2545f491u;
};
} // namespace selene

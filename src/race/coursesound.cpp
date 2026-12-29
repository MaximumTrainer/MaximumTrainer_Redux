#include "coursesound.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <tuple>
#include <utility>

namespace CourseSound {

namespace {

constexpr float kTau = 2.0f * std::numbers::pi_v<float>;

std::pair<float, float> panned(float pan)
{
    const float angle = (std::clamp(pan, -1.0f, 1.0f) + 1.0f) * kTau / 8.0f;
    return {std::cos(angle), std::sin(angle)};
}

float share(double value, double from, double to)
{
    return static_cast<float>(std::clamp((value - from) / (to - from), 0.0, 1.0));
}

} // namespace

void Mixer::Filter::tune(float hz, float q, float sampleRate)
{
    f = 2.0f * std::sin(kTau * 0.5f * std::min(hz, sampleRate * 0.16f) / sampleRate);
    damping = 1.0f / q;
}

float Mixer::Filter::bandPass(float in)
{
    low += f * band;
    band += f * (in - low - damping * band);
    return band * damping;
}

float Mixer::Filter::lowPass(float in)
{
    bandPass(in);
    return low;
}

// Paul Kellet's three-pole pink filter, brought back to about the loudness of its input.
float Mixer::Pink::next(float white)
{
    slow = 0.99765f * slow + 0.0990460f * white;
    middle = 0.96300f * middle + 0.2965164f * white;
    fast = 0.57000f * fast + 1.0526913f * white;
    return (slow + middle + fast + 0.1848f * white) * 0.35f;
}

Mixer::Mixer(int sampleRate, std::uint32_t seed) : m_rate(static_cast<float>(sampleRate)), m_seed(seed | 1U)
{
    m_tyreHiss.tune(1900.0f, 0.7f, m_rate);
    m_chain.tune(2300.0f, 1.8f, m_rate);
    m_wetHiss.tune(3000.0f, 0.8f, m_rate);
    m_rainLeft.tune(2600.0f, 0.7f, m_rate);
    m_rainRight.tune(2850.0f, 0.7f, m_rate);
    m_rainLow.tune(900.0f, 0.5f, m_rate);
    m_murmurLeft.tune(620.0f, 0.8f, m_rate);
    m_murmurRight.tune(740.0f, 0.8f, m_rate);
    m_lapping.tune(420.0f, 0.6f, m_rate);
}

void Mixer::setVolume(int percent)
{
    const float share = static_cast<float>(std::clamp(percent, 0, 100)) / 100.0f;
    m_volume = share * std::sqrt(share);
}

float Mixer::random()
{
    m_seed ^= m_seed << 13;
    m_seed ^= m_seed >> 17;
    m_seed ^= m_seed << 5;
    constexpr float kWhole = 4294967296.0f;
    return static_cast<float>(m_seed) / kWhole;
}

bool Mixer::happens(double perSec)
{
    return static_cast<double>(random()) * static_cast<double>(m_rate) < perSec;
}

void Mixer::ping(float hz, float decaySec, float level, float pan)
{
    const float turn = kTau * hz / m_rate;
    const float keep = std::exp(-1.0f / (decaySec * m_rate));
    const auto [left, right] = panned(pan);
    Ping &made = m_pings.at(m_nextPing);
    m_nextPing = (m_nextPing + 1) % m_pings.size();
    made = {level * std::sin(turn), 0.0f, 2.0f * keep * std::cos(turn), -keep * keep, left, right, static_cast<int>(decaySec * m_rate * 6.0f)};
}

void Mixer::burst(float hz, float q, float decaySec, float level, float pan, float delaySec)
{
    Burst &made = m_bursts.at(m_nextBurst);
    m_nextBurst = (m_nextBurst + 1) % m_bursts.size();
    made = {};
    made.filter.tune(hz, q, m_rate);
    made.level = level;
    made.decay = std::exp(-1.0f / (decaySec * m_rate));
    std::tie(made.left, made.right) = panned(pan);
    made.delay = static_cast<int>(delaySec * m_rate);
}

void Mixer::birdsong()
{
    // A phrase of a few notes from one bird, somewhere to one side.
    const float pan = noise() * 0.9f;
    const auto [left, right] = panned(pan);
    const float far = 0.35f + 0.65f * random();
    const float base = 2300.0f + 2300.0f * random();
    const int kind = static_cast<int>(random() * 3.0f);
    const int notes = kind == 0 ? 2 + static_cast<int>(random() * 2.0f) : 4 + static_cast<int>(random() * 5.0f);
    float atSec = 0.0f;
    for (int index = 0; index < notes; ++index) {
        Note &note = m_notes.at(m_nextNote);
        m_nextNote = (m_nextNote + 1) % m_notes.size();
        note = {};
        // Two long falling whistles, a quick trill, or a tumbling warble.
        const float lengthSec = kind == 0 ? 0.16f + 0.1f * random() : kind == 1 ? 0.045f : 0.07f + 0.07f * random();
        note.hz = kind == 0 ? base * (index % 2 == 0 ? 1.15f : 0.92f) : kind == 1 ? base * 1.25f : base * (0.85f + 0.3f * random());
        note.glide = (kind == 0 ? -0.12f : kind == 1 ? -0.3f : noise() * 0.35f) * note.hz / lengthSec;
        note.warbleHz = kind == 2 ? 28.0f + 30.0f * random() : 0.0f;
        note.warble = kind == 2 ? 0.05f * note.hz : 0.0f;
        note.length = static_cast<int>(lengthSec * m_rate);
        note.delay = static_cast<int>(atSec * m_rate);
        note.left = left * 0.06f * far;
        note.right = right * 0.06f * far;
        atSec += lengthSec + (kind == 0 ? 0.09f : kind == 1 ? 0.028f : 0.03f + 0.05f * random());
    }
}

void Mixer::shout()
{
    for (Shout &voice : m_shouts) {
        if (voice.at < voice.length)
            continue;
        voice = {};
        const bool high = random() < 0.5f;
        const float mouth = high ? 1.17f : 1.0f;
        voice.hz = high ? 290.0f + 110.0f * random() : 165.0f + 70.0f * random();
        // The mouth's two resonances for each vowel.
        struct Vowel { float firstHz, secondHz; };
        constexpr Vowel kAh{760.0f, 1250.0f}, kEh{420.0f, 2050.0f}, kOh{470.0f, 880.0f};
        const auto shape = [&](Filter &first, Filter &second, const Vowel &vowel) {
            first.tune(vowel.firstHz * mouth, 5.0f, m_rate);
            second.tune(vowel.secondHz * mouth, 7.0f, m_rate);
        };
        const float kind = random();
        float lengthSec = 0.0f;
        if (kind < 0.6f) {   // "al-lez!", up on the second half
            lengthSec = 0.42f + 0.22f * random();
            voice.split = static_cast<int>(lengthSec * 0.36f * m_rate);
            voice.rise = 0.16f + 0.14f * random();
            shape(voice.first, voice.second, kAh);
            shape(voice.firstAfter, voice.secondAfter, kEh);
        } else {             // "hey!" or a long "oh"
            const bool hey = kind < 0.82f;
            lengthSec = hey ? 0.28f + 0.15f * random() : 0.6f + 0.5f * random();
            voice.rise = hey ? 0.12f : -0.18f;
            shape(voice.first, voice.second, hey ? kEh : kOh);
        }
        voice.length = static_cast<int>(lengthSec * m_rate);
        const auto [left, right] = panned(noise());
        const float far = 0.25f + 0.75f * random();
        voice.left = left * far;
        voice.right = right * far;
        return;
    }
}

void Mixer::cowbell()
{
    // An alpine bell's partials, struck a little differently each time.
    constexpr std::array<std::array<float, 3>, 5> kPartials{{{1.0f, 1.0f, 0.22f}, {1.5f, 0.6f, 0.16f}, {2.32f, 0.45f, 0.11f},
                                                             {3.7f, 0.3f, 0.07f}, {5.3f, 0.18f, 0.04f}}};
    const float struck = 0.6f + 0.4f * random();
    for (const auto &[ratio, level, decaySec] : kPartials)
        ping(610.0f * m_bellPitch * ratio, decaySec, 0.05f * level * struck, m_bellPan);
}

// What starts this sample: things that click, drop, splash, sing or shout.
void Mixer::events()
{
    const float step = 1.0f / m_rate;
    const double speed = m_scene.speedMps;
    const float pace = share(speed, 0.5, 12.0);
    if (!m_scene.onWater) {
        // The freewheel's pawls, faster with the wheel; silent while you pedal.
        constexpr double kWheelM = 2.1;
        constexpr double kPawlTeeth = 18.0;
        if (m_scene.cadenceRpm <= 0.0 && speed > 0.8) {
            m_freewheel += static_cast<float>(speed / kWheelM * kPawlTeeth) * step;
            if (m_freewheel >= 1.0f) {
                m_freewheel -= 1.0f;
                const float level = (0.06f + 0.04f * pace) * (0.75f + 0.25f * random());
                ping(3150.0f * (0.93f + 0.14f * random()), 0.0022f, level, 0.0f);
                ping(4750.0f * (0.93f + 0.14f * random()), 0.0014f, level * 0.7f, 0.1f);
            }
        }
        // Stones: a knock as each wheel drops into a gap, the bike rattling after.
        if (m_scene.cobbles > 0.02 && speed > 0.8) {
            constexpr double kStoneM = 0.24;
            m_cobble += static_cast<float>(speed / kStoneM) * step;
            if (m_cobble >= m_nextCobble) {
                m_cobble = 0.0f;
                m_nextCobble = 0.55f + 0.9f * random();
                const float hit = static_cast<float>(m_scene.cobbles) * (0.35f + 0.65f * pace) * (0.4f + 0.6f * random());
                ping(72.0f + 26.0f * random(), 0.02f, 0.2f * hit, 0.0f);
                ping(330.0f + 60.0f * random(), 0.018f, 0.2f * hit, noise() * 0.3f);
                if (random() < 0.4f)
                    burst(1500.0f + 900.0f * random(), 2.0f, 0.012f, 0.6f * hit, noise() * 0.3f);
            }
        }
    } else if (m_scene.cadenceRpm > 0.0) {
        // Each stroke: the blades in, the knock of the gates, the run of water.
        m_stroke += static_cast<float>(m_scene.cadenceRpm / 60.0) * step;
        if (m_stroke >= 1.0f) {
            m_stroke -= 1.0f;
            for (const float side : {-0.7f, 0.7f}) {
                burst(1100.0f + 300.0f * random(), 0.8f, 0.07f, 0.5f, side, 0.01f * random());
                burst(480.0f, 0.8f, 0.2f, 0.9f, side, 0.05f);
                burst(1700.0f, 0.7f, 0.16f, 0.3f, side, 0.75f);   // dripping as they come out
            }
            ping(210.0f, 0.02f, 0.12f, 0.0f);
        }
    }
    if (m_scene.rain > 0.02) {
        const auto rain = static_cast<float>(m_scene.rain);
        if (happens(45.0 * m_scene.rain))
            ping(1300.0f + 3200.0f * random(), 0.003f + 0.004f * random(), 0.1f * rain * random(), noise());
    }
    if (m_scene.crowd > 0.03) {
        const double crowd = m_scene.crowd;
        if (happens(1.0 + 3.0 * crowd))
            shout();
        if (happens(3.0 + 15.0 * crowd))
            burst(1000.0f + 1100.0f * random(), 1.4f, 0.009f, 0.4f * (0.3f + 0.7f * random()), noise());
        if (m_bellsLeft >= 1.0f) {
            m_bellWait -= step;
            if (m_bellWait <= 0.0f) {
                m_bellWait = 0.15f + 0.05f * random();
                m_bellsLeft -= 1.0f;
                cowbell();
            }
        } else if (happens(0.12 + 0.75 * crowd)) {
            m_bellsLeft = 4.0f + 7.0f * random();
            m_bellPitch = 0.8f + 0.5f * random();
            m_bellPan = noise() * 0.8f;
        }
    }
    const double song = m_scene.nature * (1.0 - share(m_scene.rain, 0.1, 0.5));
    if (song > 0.05) {
        m_quietSec -= step;
        if (m_quietSec <= 0.0f) {
            if (m_scene.night > 0.5) {   // a cricket's chirr: three quick pulses
                const float pan = noise() * 0.35f;
                const auto [left, right] = panned(pan);
                const float hz = 4300.0f + 120.0f * random();
                for (int pulse = 0; pulse < 3; ++pulse) {
                    Note &note = m_notes.at(m_nextNote);
                    m_nextNote = (m_nextNote + 1) % m_notes.size();
                    note = {};
                    note.hz = hz;
                    note.length = static_cast<int>(0.02f * m_rate);
                    note.delay = static_cast<int>(static_cast<float>(pulse) * 0.034f * m_rate);
                    note.left = left * 0.022f;
                    note.right = right * 0.022f;
                }
                m_quietSec = 0.35f + 0.2f * random();
            } else {
                birdsong();
                m_quietSec = (1.5f + 6.5f * random()) / static_cast<float>(0.4 + 0.6 * song);
            }
        }
    }
}

void Mixer::render(float *stereo, std::size_t frames)
{
    const double speed = m_scene.onWater ? 0.0 : m_scene.speedMps;
    const bool pedalling = m_scene.cadenceRpm > 0.0 && speed > 0.5;
    const float pace = share(speed, 0.5, 13.0);
    // Where each steady sound is heading; they glide there, so nothing clicks on or off.
    Levels to;
    to.tyres = 0.18f * std::pow(pace, 0.7f);
    to.wind = 0.45f * std::pow(share(m_scene.speedMps, 3.0, 19.0), 1.7f) + 0.06f;
    to.chain = pedalling ? 0.05f + 0.05f * share(m_scene.cadenceRpm, 60.0, 110.0) : 0.0f;
    to.wet = 0.07f * static_cast<float>(m_scene.wet) * pace;
    to.rain = 0.06f * static_cast<float>(m_scene.rain);
    to.murmur = 0.1f * std::pow(static_cast<float>(std::clamp(m_scene.crowd, 0.0, 1.0)), 0.8f);
    to.lapping = m_scene.onWater ? 0.35f + 0.5f * share(m_scene.speedMps, 0.5, 5.0) : 0.0f;
    to.all = m_scene.riding ? 1.0f : 0.0f;
    m_tyre.tune(170.0f + 34.0f * static_cast<float>(std::min(speed, 22.0)), 0.7f, m_rate);
    const float windHz = 260.0f + 26.0f * static_cast<float>(std::min(m_scene.speedMps, 22.0));
    m_windLeft.tune(windHz, 0.6f, m_rate);
    m_windRight.tune(windHz * 1.12f, 0.6f, m_rate);

    const float glide = 1.0f - std::exp(-1.0f / (0.18f * m_rate));
    const float slowGlide = 1.0f - std::exp(-1.0f / (0.7f * m_rate));
    const float linksPerSec = static_cast<float>(m_scene.cadenceRpm / 60.0 * 50.0);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        m_now.tyres += (to.tyres - m_now.tyres) * glide;
        m_now.wind += (to.wind - m_now.wind) * slowGlide;
        m_now.chain += (to.chain - m_now.chain) * glide;
        m_now.wet += (to.wet - m_now.wet) * slowGlide;
        m_now.rain += (to.rain - m_now.rain) * slowGlide;
        m_now.murmur += (to.murmur - m_now.murmur) * slowGlide;
        m_now.lapping += (to.lapping - m_now.lapping) * slowGlide;
        m_now.all += (to.all - m_now.all) * glide;
        m_volumeNow += (m_volume - m_volumeNow) * glide;
        // Gliding never quite arrives: nothing left is nothing, not ever smaller numbers, which are slow to work with.
        for (const auto &[level, target] : {std::pair{&m_now.chain, to.chain}, {&m_now.wet, to.wet}, {&m_now.rain, to.rain}, {&m_now.murmur, to.murmur},
                                            {&m_now.tyres, to.tyres}, {&m_now.lapping, to.lapping}, {&m_now.all, to.all}, {&m_volumeNow, m_volume}})
            if (target <= 0.0f && *level < 1e-7f)
                *level = 0.0f;
        const float master = m_now.all * m_volumeNow;
        if (master < 1e-5f && to.all * m_volume < 1e-5f) {
            stereo[2 * frame] = stereo[2 * frame + 1] = 0.0f;
            continue;
        }
        if (m_scene.riding)
            events();
        if (happens(0.8))
            m_gustTo = 0.45f + 0.55f * random();
        m_gust += (m_gustTo - m_gust) * slowGlide;

        const float grit = m_road.next(noise());
        const float air = m_air.next(noise());
        const float airLeft = m_airLeft.next(noise());
        const float airRight = m_airRight.next(noise());
        float middle = m_now.tyres * (m_tyre.bandPass(grit) + 0.16f * m_tyreHiss.bandPass(grit));
        // The chain's links over the teeth: a soft purr at their rate.
        m_link += linksPerSec / m_rate;
        m_link -= std::floor(m_link);
        const float bite = m_link < 0.35f ? 1.0f - m_link / 0.35f : 0.0f;
        middle += m_now.chain * bite * m_chain.bandPass(grit);
        middle += m_now.wet * m_wetHiss.bandPass(grit);
        const float lapped = m_lapping.bandPass(air) * m_now.lapping * (0.35f + 0.65f * m_gust) * 0.25f;
        middle += lapped;
        float left = middle + m_now.wind * m_gust * m_windLeft.lowPass(airLeft) * 0.5f;
        float right = middle + m_now.wind * m_gust * m_windRight.lowPass(airRight) * 0.5f;
        const float patter = m_now.rain * 0.5f * m_rainLow.bandPass(air);
        left += m_now.rain * m_rainLeft.bandPass(airLeft) + patter;
        right += m_now.rain * m_rainRight.bandPass(airRight) + patter;
        const float murmur = m_now.murmur * (0.75f + 0.25f * m_gust);
        left += murmur * m_murmurLeft.bandPass(airLeft);
        right += murmur * m_murmurRight.bandPass(airRight);

        for (Ping &each : m_pings) {
            if (each.samples <= 0)
                continue;
            --each.samples;
            const float out = each.now;
            const float next = each.a1 * each.now + each.a2 * each.before;
            each.before = each.now;
            each.now = next;
            left += out * each.left;
            right += out * each.right;
        }
        for (Burst &each : m_bursts) {
            if (each.delay > 0) {
                --each.delay;
                continue;
            }
            if (each.level < 1e-4f)
                continue;
            const float out = each.filter.bandPass(noise()) * each.level;
            each.level *= each.decay;
            left += out * each.left;
            right += out * each.right;
        }
        for (Note &each : m_notes) {
            if (each.delay > 0) {
                --each.delay;
                continue;
            }
            if (each.at >= each.length)
                continue;
            const float sec = static_cast<float>(each.at) / m_rate;
            const float along = static_cast<float>(each.at) / static_cast<float>(each.length);
            const float hz = each.hz + each.glide * sec + each.warble * std::sin(kTau * each.warbleHz * sec);
            each.phase += hz / m_rate;
            const float swell = std::sin(kTau * 0.5f * along);
            const float out = std::sin(kTau * each.phase) * swell * swell;
            ++each.at;
            left += out * each.left;
            right += out * each.right;
        }
        for (Shout &each : m_shouts) {
            if (each.at >= each.length)
                continue;
            const float along = static_cast<float>(each.at) / static_cast<float>(each.length);
            const float sec = static_cast<float>(each.at) / m_rate;
            const float hz = each.hz * (1.0f + each.rise * along + 0.012f * std::sin(kTau * 5.6f * sec));
            each.phase += hz / m_rate;
            each.phase -= std::floor(each.phase);
            const float throat = (1.0f - 2.0f * each.phase) * 0.8f + 0.06f * noise();
            float envelope = std::min(1.0f, sec / 0.03f) * std::min(1.0f, (1.0f - along) / 0.35f);
            const bool after = each.split > 0 && each.at >= each.split;
            if (each.split > 0) {   // the "l" between the two halves
                constexpr float kClosedSec = 0.045f;
                const float apart = std::abs(static_cast<float>(each.at - each.split)) / m_rate;
                envelope *= 0.3f + 0.7f * std::min(1.0f, apart / kClosedSec);
            }
            Filter &first = after ? each.firstAfter : each.first;
            Filter &second = after ? each.secondAfter : each.second;
            const float out = (first.bandPass(throat) + 0.7f * second.bandPass(throat)) * envelope * 0.65f;
            ++each.at;
            left += out * each.left;
            right += out * each.right;
        }
        stereo[2 * frame] = std::tanh(left * master);
        stereo[2 * frame + 1] = std::tanh(right * master);
    }
}

} // namespace CourseSound

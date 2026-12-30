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
    m_shake.tune(120.0f, 0.7f, m_rate);
    m_rattle.tune(900.0f, 0.5f, m_rate);
    m_dropsLeft.tune(2600.0f, 0.5f, m_rate);
    m_dropsRight.tune(2900.0f, 0.5f, m_rate);
    m_lapping.tune(420.0f, 0.6f, m_rate);
}

void Mixer::setScene(const Scene &scene)
{
    m_scene = scene;
    // The splash keeps its own time between scenes; what it is off from the
    // oars on screen it makes up over the next moment, never by a jump.
    const double off = scene.stroke - static_cast<double>(m_stroke);
    m_strokeOff = static_cast<float>(off - std::round(off));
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

// Each kind of animal near enough calls now and then, never on top of itself.
void Mixer::startCalls()
{
    constexpr double kFaintest = 0.02;
    const float step = 1.0f / m_rate;
    for (std::size_t kind = 0; kind < kAnimals; ++kind) {
        Voice &voice = m_voices.at(kind);
        if (voice.clip || m_scene.animals.at(kind).level < kFaintest || !m_clips)
            continue;
        voice.waitSec -= step;
        if (voice.waitSec > 0.0f)
            continue;
        const auto animal = static_cast<Animal>(kind);
        const auto fits = [animal](const Clip &clip) { return clip.animal == animal && !clip.samples.empty(); };
        const auto count = std::count_if(m_clips->cbegin(), m_clips->cend(), fits);
        if (count == 0)
            continue;
        auto pick = static_cast<std::ptrdiff_t>(random() * static_cast<float>(count));
        for (const Clip &clip : *m_clips)
            if (fits(clip) && pick-- == 0)
                voice.clip = &clip;
        if (!voice.clip)
            continue;
        const bool bell = animal == Animal::CowBell || animal == Animal::SheepBell;
        voice.at = 0.0;
        // Another animal, another voice: a little higher or lower.
        voice.step = static_cast<double>(voice.clip->rate / m_rate * (0.94f + 0.12f * random()));
        voice.waitSec = bell ? 0.5f + 2.5f * random() : 3.0f + 7.0f * random();
        voice.left = voice.right = 0.0f;
    }
}

// What starts this sample: things that click, drop, splash or sing.
void Mixer::events()
{
    const float step = 1.0f / m_rate;
    const double speed = m_scene.speedMps;
    const float pace = share(speed, 0.5, 12.0);
    if (!m_scene.bike) {
        // Not wanted: only the weather, the birds and the fans.
    } else if (!m_scene.onWater) {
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
        // Stones: each jolts the bike as a wheel drops into a gap. The jolts swell the rumble rather than
        // knock one by one, which would sound like popcorn.
        if (m_scene.cobbles > 0.02 && speed > 0.8) {
            constexpr double kStoneM = 0.17;
            m_cobble += static_cast<float>(speed / kStoneM) * step;
            if (m_cobble >= m_nextCobble) {
                m_cobble = 0.0f;
                m_nextCobble = 0.6f + 0.8f * random();
                m_joltTo = 0.35f + 0.65f * random();
            }
        }
    } else if (m_scene.cadenceRpm > 0.0) {
        // Each stroke one splash, as the blades go in, the water rushing after them.
        const auto perSec = static_cast<float>(m_scene.cadenceRpm / 60.0);
        constexpr float kCatchUpSec = 0.3f;
        const float caughtUp = std::clamp(m_strokeOff / kCatchUpSec, -0.8f * perSec, 2.0f * perSec) * step;
        m_strokeOff -= caughtUp;
        m_stroke += perSec * step + caughtUp;
        if (m_stroke >= 1.0f) {
            m_stroke -= 1.0f;
            for (const float side : {-0.7f, 0.7f}) {
                burst(950.0f + 200.0f * random(), 0.8f, 0.06f, 0.45f, side);
                burst(460.0f, 0.8f, 0.22f, 0.8f, side, 0.03f);
            }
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
    const double speed = m_scene.onWater || !m_scene.bike ? 0.0 : m_scene.speedMps;
    const bool pedalling = m_scene.cadenceRpm > 0.0 && speed > 0.5;
    const float pace = share(speed, 0.5, 13.0);
    // Where each steady sound is heading; they glide there, so nothing clicks on or off.
    Levels to;
    to.tyres = 0.1f * std::pow(pace, 0.7f);
    to.wind = m_scene.wind ? 0.45f * std::pow(share(m_scene.speedMps, 3.0, 19.0), 1.7f) + 0.06f : 0.0f;
    to.chain = pedalling ? 0.025f + 0.025f * share(m_scene.cadenceRpm, 60.0, 110.0) : 0.0f;
    to.wet = 0.07f * static_cast<float>(m_scene.wet) * pace;
    to.rain = 0.06f * static_cast<float>(m_scene.rain);
    to.fans = 0.3f * std::pow(static_cast<float>(std::clamp(m_scene.crowd, 0.0, 1.0)), 0.8f);
    to.stones = speed > 0.8 && m_scene.bike ? static_cast<float>(m_scene.cobbles) * (0.3f + 0.7f * pace) : 0.0f;
    to.lapping = m_scene.onWater && m_scene.bike ? 0.12f + 0.13f * share(m_scene.speedMps, 0.5, 5.0) : 0.0f;
    to.all = m_scene.riding ? 1.0f : 0.0f;
    m_tyre.tune(170.0f + 34.0f * static_cast<float>(std::min(speed, 22.0)), 0.7f, m_rate);
    const float windHz = 260.0f + 26.0f * static_cast<float>(std::min(m_scene.speedMps, 22.0));
    m_windLeft.tune(windHz, 0.6f, m_rate);
    m_windRight.tune(windHz * 1.12f, 0.6f, m_rate);

    const float glide = 1.0f - std::exp(-1.0f / (0.18f * m_rate));
    const float joltGlide = 1.0f - std::exp(-1.0f / (0.012f * m_rate));
    const float slowGlide = 1.0f - std::exp(-1.0f / (0.7f * m_rate));
    // How loud each kind of animal is in each ear.
    constexpr std::array<float, kAnimals> kLoudness{1.1f, 1.0f, 1.0f, 0.75f, 0.85f, 0.65f, 0.6f};
    std::array<std::pair<float, float>, kAnimals> heard;
    for (std::size_t kind = 0; kind < kAnimals; ++kind) {
        const Near &near = m_scene.animals.at(kind);
        const auto [left, right] = panned(static_cast<float>(near.pan));
        const float loud = kLoudness.at(kind) * static_cast<float>(std::clamp(near.level, 0.0, 1.0));
        heard.at(kind) = {left * loud, right * loud};
    }
    const float linksPerSec = static_cast<float>(m_scene.cadenceRpm / 60.0 * 50.0);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        m_now.tyres += (to.tyres - m_now.tyres) * glide;
        m_now.wind += (to.wind - m_now.wind) * slowGlide;
        m_now.chain += (to.chain - m_now.chain) * glide;
        m_now.wet += (to.wet - m_now.wet) * slowGlide;
        m_now.stones += (to.stones - m_now.stones) * glide;
        m_now.rain += (to.rain - m_now.rain) * slowGlide;
        m_now.fans += (to.fans - m_now.fans) * slowGlide;
        m_now.lapping += (to.lapping - m_now.lapping) * slowGlide;
        m_now.all += (to.all - m_now.all) * glide;
        m_volumeNow += (m_volume - m_volumeNow) * glide;
        // Gliding never quite arrives: nothing left is nothing, not ever smaller numbers, which are slow to work with.
        for (const auto &[level, target] : {std::pair{&m_now.chain, to.chain}, {&m_now.wet, to.wet}, {&m_now.rain, to.rain}, {&m_now.stones, to.stones}, {&m_now.fans, to.fans},
                                            {&m_now.tyres, to.tyres}, {&m_now.lapping, to.lapping}, {&m_now.wind, to.wind}, {&m_now.all, to.all}, {&m_volumeNow, m_volume}})
            if (target <= 0.0f && *level < 1e-7f)
                *level = 0.0f;
        const float master = m_now.all * m_volumeNow;
        if (master < 1e-5f && to.all * m_volume < 1e-5f) {
            stereo[2 * frame] = stereo[2 * frame + 1] = 0.0f;
            continue;
        }
        if (m_scene.riding) {
            events();
            startCalls();
        }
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
        // A stone takes a moment to come up through the tyre.
        m_jolt += (m_joltTo - m_jolt) * joltGlide;
        middle += m_now.stones * m_jolt * (0.28f * m_shake.bandPass(grit) + 0.055f * m_rattle.bandPass(grit));
        middle += m_now.wet * m_wetHiss.bandPass(grit);
        const float lapped = m_lapping.bandPass(air) * m_now.lapping * (0.35f + 0.65f * m_gust) * 0.25f;
        middle += lapped;
        float left = middle + m_now.wind * m_gust * m_windLeft.lowPass(airLeft) * 0.5f;
        float right = middle + m_now.wind * m_gust * m_windRight.lowPass(airRight) * 0.5f;
        const float patter = m_now.rain * 0.5f * m_rainLow.bandPass(air);
        // Drops on the road tick, hundreds a second: no note to any of them, which would be water on water.
        constexpr double kDropsPerSec = 260.0;
        const float dropLeft = happens(kDropsPerSec) ? noise() : 0.0f;
        const float dropRight = happens(kDropsPerSec) ? noise() : 0.0f;
        constexpr float kDrops = 5.0f;
        left += m_now.rain * (m_rainLeft.bandPass(airLeft) + kDrops * m_dropsLeft.bandPass(dropLeft)) + patter;
        right += m_now.rain * (m_rainRight.bandPass(airRight) + kDrops * m_dropsRight.bandPass(dropRight)) + patter;
        if (m_applause && !m_applause->samples.empty() && m_now.fans > 0.0f) {
            // The same crowd from two places in the recording, so it is all around.
            const std::vector<float> &claps = m_applause->samples;
            const std::size_t at = m_applauseAt.first;
            left += m_now.fans * std::lerp(claps[at], claps[(at + 1) % claps.size()], m_applauseAt.second);
            const std::size_t other = (at + claps.size() / 2) % claps.size();
            right += m_now.fans * std::lerp(claps[other], claps[(other + 1) % claps.size()], m_applauseAt.second);
            m_applauseAt.second += m_applause->rate / m_rate;
            while (m_applauseAt.second >= 1.0f) {
                m_applauseAt.second -= 1.0f;
                m_applauseAt.first = (m_applauseAt.first + 1) % claps.size();
            }
        }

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
        for (std::size_t kind = 0; kind < kAnimals; ++kind) {
            Voice &voice = m_voices.at(kind);
            if (!voice.clip)
                continue;
            const auto [toLeft, toRight] = heard.at(kind);
            voice.left += (toLeft - voice.left) * glide;
            voice.right += (toRight - voice.right) * glide;
            const auto index = static_cast<std::size_t>(voice.at);
            if (index + 1 >= voice.clip->samples.size()) {
                voice.clip = nullptr;
                continue;
            }
            const auto between = static_cast<float>(voice.at - static_cast<double>(index));
            const float out = std::lerp(voice.clip->samples[index], voice.clip->samples[index + 1], between);
            voice.at += voice.step;
            left += out * voice.left;
            right += out * voice.right;
        }
        stereo[2 * frame] = std::tanh(left * master);
        stereo[2 * frame + 1] = std::tanh(right * master);
    }
}

} // namespace CourseSound

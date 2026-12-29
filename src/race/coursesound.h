#ifndef COURSESOUND_H
#define COURSESOUND_H

#include <array>
#include <cstddef>
#include <cstdint>

///
/// The sounds of the road, made as you ride rather than played from
/// recordings: tyres, wind, chain and freewheel, cobbles, rain, birds, and
/// the fans; on water the oars. No audio device here: it fills a buffer.
///
namespace CourseSound {

/// What there is to hear, from the race and the place you are at.
struct Scene {
    bool riding = false;       // false: everything fades out (paused, over)
    bool onWater = false;
    double speedMps = 0.0;
    double cadenceRpm = 0.0;   // on water the stroke rate; 0 with speed: freewheeling
    double cobbles = 0.0;      // each of these 0..1
    double rain = 0.0;
    double wet = 0.0;
    double crowd = 0.0;
    double nature = 0.0;       // birds by day, crickets by night
    double night = 0.0;
};

class Mixer
{
public:
    explicit Mixer(int sampleRate, std::uint32_t seed = 0x9e3779b9U);

    void setScene(const Scene &scene) { m_scene = scene; }
    /// 0..100, as the slider: half way sounds about half as loud.
    void setVolume(int percent);
    /// Writes \a frames of interleaved stereo, -1..1.
    void render(float *stereo, std::size_t frames);

private:
    /// A state variable filter: band and low outputs of the same input.
    struct Filter {
        float low = 0.0f, band = 0.0f, f = 0.1f, damping = 1.0f;
        void tune(float hz, float q, float sampleRate);
        float bandPass(float in);
        float lowPass(float in);
    };
    /// A struck thing ringing out: a click, a drop, a bell's partial.
    struct Ping {
        float now = 0.0f, before = 0.0f, a1 = 0.0f, a2 = 0.0f, left = 0.0f, right = 0.0f;
        int samples = 0;
    };
    /// A burst of noise dying away: a clap, a splash.
    struct Burst {
        Filter filter;
        float level = 0.0f, decay = 0.0f, left = 0.0f, right = 0.0f;
        int delay = 0;
    };
    /// A bird's note: a gliding whistle.
    struct Note {
        float phase = 0.0f, hz = 0.0f, glide = 0.0f, warbleHz = 0.0f, warble = 0.0f, left = 0.0f, right = 0.0f;
        int at = 0, length = 0, delay = 0;
    };
    /// Someone shouting: a voice through its mouth's two resonances.
    struct Shout {
        Filter first, second, firstAfter, secondAfter;   // the second pair from \a split on, if any
        float phase = 0.0f, hz = 0.0f, rise = 0.0f, left = 0.0f, right = 0.0f;
        int at = 0, length = 0, split = 0;
    };
    struct Levels {
        float tyres = 0.0f, wind = 0.0f, chain = 0.0f, wet = 0.0f, rain = 0.0f, murmur = 0.0f, lapping = 0.0f, all = 0.0f;
    };

    float random();                             // 0..1
    float noise() { return random() * 2.0f - 1.0f; }
    /// Noise as soft as the outdoors: each octave as loud as the next.
    struct Pink {
        float slow = 0.0f, middle = 0.0f, fast = 0.0f;
        float next(float white);
    };
    bool happens(double perSec);                // this sample, at that rate
    void ping(float hz, float decaySec, float level, float pan);
    void burst(float hz, float q, float decaySec, float level, float pan, float delaySec = 0.0f);
    void events();
    void birdsong();
    void shout();
    void cowbell();

    float m_rate;
    std::uint32_t m_seed;
    Scene m_scene;
    float m_volume = 0.0f;
    float m_volumeNow = 0.0f;
    Levels m_now;
    std::array<Ping, 96> m_pings{};
    std::array<Burst, 72> m_bursts{};
    std::array<Note, 24> m_notes{};
    std::array<Shout, 14> m_shouts{};
    std::size_t m_nextPing = 0, m_nextBurst = 0, m_nextNote = 0;
    Filter m_tyre, m_tyreHiss, m_windLeft, m_windRight, m_chain, m_wetHiss, m_rainLeft, m_rainRight, m_rainLow, m_murmurLeft,
        m_murmurRight, m_lapping;
    Pink m_road, m_air, m_airLeft, m_airRight;
    float m_gust = 0.5f, m_gustTo = 0.5f;
    float m_freewheel = 0.0f, m_link = 0.0f, m_stroke = 0.0f, m_cobble = 0.0f, m_nextCobble = 1.0f;
    float m_bellsLeft = 0.0f, m_bellPitch = 1.0f, m_bellPan = 0.0f, m_bellWait = 0.0f;
    float m_quietSec = 0.5f;   // until the next bird sings
};

} // namespace CourseSound

#endif // COURSESOUND_H

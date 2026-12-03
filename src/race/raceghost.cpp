#include "raceghost.h"

#include <algorithm>
#include <cmath>
#include <utility>

RaceGhost::RaceGhost(QVector<float> distanceAtSecond, double finishSec, double finishDistanceM)
    : m_track(std::move(distanceAtSecond)), m_finishSec(finishSec), m_finishDistanceM(finishDistanceM)
{
    // A recorded ride never goes backwards; keep it so for the time lookup.
    for (qsizetype index = 1; index < m_track.size(); ++index)
        m_track[index] = std::max(m_track.at(index), m_track.at(index - 1));
}

double RaceGhost::distanceAt(double raceSec) const
{
    if (m_track.isEmpty())
        return 0.0;
    if (raceSec >= m_finishSec)
        return m_finishDistanceM;
    if (raceSec <= 0.0)
        return m_track.constFirst();
    const auto second = static_cast<qsizetype>(std::floor(raceSec));
    const double share = raceSec - static_cast<double>(second);
    const double from = m_track.at(std::min(second, m_track.size() - 1));
    const double to = second + 1 < m_track.size() ? m_track.at(second + 1) : m_finishDistanceM;
    if (second + 1 >= m_track.size()) {
        // Between the last whole second and the line.
        const double span = m_finishSec - static_cast<double>(m_track.size() - 1);
        const double into = raceSec - static_cast<double>(m_track.size() - 1);
        return span > 0.0 ? from + (m_finishDistanceM - from) * std::clamp(into / span, 0.0, 1.0) : from;
    }
    return from + (to - from) * share;
}

std::optional<double> RaceGhost::timeAt(double distanceM) const
{
    if (m_track.isEmpty() || distanceM < m_track.constFirst())
        return std::nullopt;
    if (distanceM >= m_finishDistanceM)
        return m_finishSec;
    const auto after = std::lower_bound(m_track.cbegin(), m_track.cend(), static_cast<float>(distanceM));
    if (after == m_track.cend()) {
        const double last = m_track.constLast();
        const double lastSec = static_cast<double>(m_track.size() - 1);
        const double span = m_finishDistanceM - last;
        return span > 0.0 ? lastSec + (m_finishSec - lastSec) * (distanceM - last) / span : lastSec;
    }
    const auto second = static_cast<double>(after - m_track.cbegin());
    if (after == m_track.cbegin())
        return 0.0;
    const double to = *after;
    const double from = *(after - 1);
    return to > from ? second - 1.0 + (distanceM - from) / (to - from) : second;
}

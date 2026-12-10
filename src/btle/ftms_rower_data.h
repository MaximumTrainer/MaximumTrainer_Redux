#ifndef FTMS_ROWER_DATA_H
#define FTMS_ROWER_DATA_H

#include <QByteArray>
#include <QtGlobal>

#include <optional>

/*
 * FTMS Rower Data (0x2AD1) decoder, shared by the desktop (BtleHub) and web
 * (BtleHubWasm) hubs so both builds read a rower the same way.
 *
 * Each field is set only when the flags say the packet carries it and the
 * packet is long enough to hold it.
 */
struct FtmsRowerData
{
    std::optional<double>  strokeRateSpm;       ///< bit 0 clear, u8 in 0.5 spm
    std::optional<quint16> strokeCount;         ///< bit 0 clear, u16
    std::optional<double>  averageStrokeRateSpm; ///< bit 1, u8 in 0.5 spm
    std::optional<quint32> totalDistanceM;      ///< bit 2, u24 metres
    /// bit 3, u16 seconds per 500 m; 0 when the rower reports none (0 or 0xFFFF)
    std::optional<quint16> instantaneousPaceSec;
    std::optional<quint16> averagePaceSec;      ///< bit 4, u16 seconds per 500 m
    std::optional<qint16>  instantaneousPowerW; ///< bit 5, s16 watts

    static FtmsRowerData parse(const QByteArray &data)
    {
        FtmsRowerData result;
        if (data.size() < 2)
            return result;

        const quint16 flags = static_cast<quint8>(data[0]) | (static_cast<quint8>(data[1]) << 8);
        qsizetype offset = 2;
        auto has = [&](qsizetype bytes) { return offset + bytes <= data.size(); };
        auto byteAt = [&](qsizetype index) { return static_cast<quint32>(static_cast<quint8>(data[index])); };
        auto readU8 = [&]() { return static_cast<quint8>(byteAt(offset++)); };
        auto readU16 = [&]() {
            const quint16 value = static_cast<quint16>(byteAt(offset) | (byteAt(offset + 1) << 8));
            offset += 2;
            return value;
        };
        auto readU24 = [&]() {
            const quint32 value = byteAt(offset) | (byteAt(offset + 1) << 8) | (byteAt(offset + 2) << 16);
            offset += 3;
            return value;
        };

        // Bit 0 is "More Data": stroke rate and stroke count are present when it
        // is CLEAR. A field cut off by a short packet ends the decoding, since
        // every later field's position depends on it.
        if (!(flags & 0x0001)) {
            if (!has(3)) return result;
            result.strokeRateSpm = readU8() * 0.5;
            result.strokeCount = readU16();
        }
        if (flags & 0x0002) {
            if (!has(1)) return result;
            result.averageStrokeRateSpm = readU8() * 0.5;
        }
        if (flags & 0x0004) {
            if (!has(3)) return result;
            result.totalDistanceM = readU24();
        }
        if (flags & 0x0008) {
            if (!has(2)) return result;
            const quint16 pace = readU16();
            result.instantaneousPaceSec = pace == 0xFFFF ? 0 : pace;
        }
        if (flags & 0x0010) {
            if (!has(2)) return result;
            result.averagePaceSec = readU16();
        }
        if (flags & 0x0020) {
            if (!has(2)) return result;
            result.instantaneousPowerW = static_cast<qint16>(readU16());
        }
        return result;
    }
};

#endif // FTMS_ROWER_DATA_H

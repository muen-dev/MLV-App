#include "DngStretchBaker.h"
#include "BatchLogger.h"

extern "C" {
#include "../dng/dng.h"
}

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace {

quint16 read16le(const QByteArray &data, int offset)
{
    return quint16(quint8(data[offset])) | (quint16(quint8(data[offset + 1])) << 8);
}

quint32 read32le(const QByteArray &data, int offset)
{
    return quint32(quint8(data[offset])) |
           (quint32(quint8(data[offset + 1])) << 8) |
           (quint32(quint8(data[offset + 2])) << 16) |
           (quint32(quint8(data[offset + 3])) << 24);
}

void write16le(QByteArray &data, int offset, quint16 value)
{
    data[offset] = char(value & 0xFF);
    data[offset + 1] = char((value >> 8) & 0xFF);
}

void write32le(QByteArray &data, int offset, quint32 value)
{
    data[offset] = char(value & 0xFF);
    data[offset + 1] = char((value >> 8) & 0xFF);
    data[offset + 2] = char((value >> 16) & 0xFF);
    data[offset + 3] = char((value >> 24) & 0xFF);
}

int findIfdEntry(const QByteArray &header, int ifdOffset, quint16 wantedTag, quint16 *typeOut = nullptr, quint32 *countOut = nullptr)
{
    const int count = read16le(header, ifdOffset);
    for (int i = 0; i < count; ++i)
    {
        const int entry = ifdOffset + 2 + i * 12;
        const quint16 tag = read16le(header, entry);
        if (tag != wantedTag) continue;
        if (typeOut) *typeOut = read16le(header, entry + 2);
        if (countOut) *countOut = read32le(header, entry + 4);
        return entry;
    }
    return -1;
}

void fail(QString *error, const QString &message)
{
    if (error) *error = message;
    if (!message.isEmpty()) BatchLogger::err(QStringLiteral("[BAKE] ERROR %1\n").arg(message));
}

} // namespace

bool DngStretchBaker::bakeFile(const QString &dngPath, int factorX, QString *error)
{
    if (factorX < 2)
    {
        fail(error, QStringLiteral("Bake stretch needs a horizontal factor of 2 or more"));
        return false;
    }

    QFile input(dngPath);
    if (!input.open(QIODevice::ReadOnly))
    {
        fail(error, QStringLiteral("Cannot read %1").arg(dngPath));
        return false;
    }
    const QByteArray fileData = input.readAll();
    input.close();
    if (fileData.size() < 64 || fileData[0] != 'I' || fileData[1] != 'I' || read16le(fileData, 2) != 42)
    {
        fail(error, QStringLiteral("Not a little-endian TIFF/DNG: %1").arg(dngPath));
        return false;
    }

    const int ifdOffset = int(read32le(fileData, 4));
    const int widthEntry = findIfdEntry(fileData, ifdOffset, 0x0100);
    const int heightEntry = findIfdEntry(fileData, ifdOffset, 0x0101);
    const int bitsEntry = findIfdEntry(fileData, ifdOffset, 0x0102);
    const int stripOffsetEntry = findIfdEntry(fileData, ifdOffset, 0x0111);
    const int stripBytesEntry = findIfdEntry(fileData, ifdOffset, 0x0117);
    const int defaultCropSizeEntry = findIfdEntry(fileData, ifdOffset, 0xc620);
    const int defaultScaleEntry = findIfdEntry(fileData, ifdOffset, 0xc61e);
    const int activeAreaEntry = findIfdEntry(fileData, ifdOffset, 0xc68d);
    if (widthEntry < 0 || heightEntry < 0 || bitsEntry < 0 || stripOffsetEntry < 0 ||
        stripBytesEntry < 0 || defaultCropSizeEntry < 0 || defaultScaleEntry < 0 || activeAreaEntry < 0)
    {
        fail(error, QStringLiteral("Required DNG tags are missing: %1").arg(dngPath));
        return false;
    }

    const int width = int(read32le(fileData, widthEntry + 8));
    const int height = int(read32le(fileData, heightEntry + 8));
    const int bits = read16le(fileData, bitsEntry + 8);
    const int stripOffset = int(read32le(fileData, stripOffsetEntry + 8));
    const int stripBytes = int(read32le(fileData, stripBytesEntry + 8));
    if (bits != 14 || width <= 0 || height <= 0 || (width & 1) || stripOffset < 8 ||
        stripOffset + stripBytes > fileData.size())
    {
        fail(error, QStringLiteral("Baked DNG stretch expects an uncompressed 14-bit RGGB frame: %1").arg(dngPath));
        return false;
    }
    const int outWidth = width * factorX;
    const size_t sourcePixels = size_t(width) * size_t(height);
    const size_t outputPixels = size_t(outWidth) * size_t(height);
    const size_t outputBytes = outputPixels * 14 / 8;
    const size_t words = size_t(stripBytes) / 2;

    /* Read the 14-bit packed payload as big-endian 16-bit words, matching the
     * DNG on disk. The top pad lets the 32-bit-bitstream fetch read two words
     * at the end without a branch. */
    std::vector<uint16_t> packedWords(words + 2, 0);
    const uchar *raw = reinterpret_cast<const uchar *>(fileData.constData() + stripOffset);
    for (size_t i = 0; i < words; ++i)
        packedWords[i] = uint16_t((uint16_t(raw[i * 2]) << 8) | uint16_t(raw[i * 2 + 1]));

    std::vector<uint16_t> source(sourcePixels);
    for (size_t pixel = 0; pixel < sourcePixels; ++pixel)
    {
        const uint64_t bitOffset = uint64_t(pixel) * 14;
        const size_t word = size_t(bitOffset >> 4);
        const uint32_t shift = uint32_t(bitOffset & 15);
        const uint32_t combined = uint32_t(packedWords[word]) | (uint32_t(packedWords[word + 1]) << 16);
        uint32_t rotate = (16u + (32u - 14u) - shift) & 31u;
        uint32_t data = rotate == 0 ? combined : ((combined >> rotate) | (combined << (32u - rotate)));
        source[pixel] = uint16_t(data & 0x3FFF);
    }

    /* Each parity is one Bayer colour plane. Resampling the two planes
     * separately preserves the 2x2 RGGB placement while widening the frame. */
    std::vector<uint16_t> baked(outputPixels);
    const int sourcePlane = width / 2;
    const int outputPlane = outWidth / 2;
    for (int y = 0; y < height; ++y)
    {
        for (int parity = 0; parity < 2; ++parity)
        {
            const uint16_t *row = source.data() + size_t(y) * size_t(width);
            uint16_t *dstRow = baked.data() + size_t(y) * size_t(outWidth);
            for (int j = 0; j < outputPlane; ++j)
            {
                float u = float(j) / float(factorX);
                int i0 = int(std::floor(u));
                if (i0 >= sourcePlane) i0 = sourcePlane - 1;
                if (i0 < 0) i0 = 0;
                const int i1 = std::min(i0 + 1, sourcePlane - 1);
                const float frac = u - float(i0);
                const float value = float(row[parity + 2 * i0]) * (1.0f - frac) +
                                    float(row[parity + 2 * i1]) * frac;
                int rounded = int(std::lround(value));
                if (rounded < 0) rounded = 0;
                if (rounded > 0x3FFF) rounded = 0x3FFF;
                dstRow[parity + 2 * j] = uint16_t(rounded);
            }
        }
    }

    std::vector<uint16_t> packedOut(outputBytes / 2);
    dng_pack_image_bits(packedOut.data(), baked.data(), outWidth, height, 14, 1);

    QByteArray header = fileData.left(stripOffset);
    write32le(header, widthEntry + 8, quint32(outWidth));
    write32le(header, stripBytesEntry + 8, quint32(outputBytes));
    write16le(header, defaultCropSizeEntry + 8, quint16(outWidth));
    write16le(header, defaultCropSizeEntry + 10, quint16(height));
    const int activeAreaOffset = int(read32le(header, activeAreaEntry + 8));
    write32le(header, activeAreaOffset, 0);
    write32le(header, activeAreaOffset + 4, 0);
    write32le(header, activeAreaOffset + 8, quint32(height));
    write32le(header, activeAreaOffset + 12, quint32(outWidth));
    /* Baked pixels are square; do not let Resolve see the old 3:1 PAR tag. */
    const int defaultScaleOffset = int(read32le(header, defaultScaleEntry + 8));
    for (int i = 0; i < 4; ++i) write32le(header, defaultScaleOffset + i * 4, 1);

    const QString temporary = dngPath + QStringLiteral(".bake-tmp");
    QFile output(temporary);
    if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate))
    {
        fail(error, QStringLiteral("Cannot write %1").arg(temporary));
        return false;
    }
    const qint64 wroteHeader = output.write(header);
    const qint64 wrotePayload = output.write(reinterpret_cast<const char *>(packedOut.data()), qint64(outputBytes));
    output.close();
    if (wroteHeader != header.size() || wrotePayload != qint64(outputBytes))
    {
        QFile::remove(temporary);
        fail(error, QStringLiteral("Short write while baking %1").arg(dngPath));
        return false;
    }
    if (!QFile::remove(dngPath) || !QFile::rename(temporary, dngPath))
    {
        QFile::remove(temporary);
        fail(error, QStringLiteral("Could not replace %1 with baked DNG").arg(dngPath));
        return false;
    }

    BatchLogger::out(QStringLiteral("[BATCH] BAKED %1 %2x%3 -> %4x%5 factor=%6\n")
                         .arg(QFileInfo(dngPath).fileName())
                         .arg(width).arg(height).arg(outWidth).arg(height).arg(factorX));
    return true;
}

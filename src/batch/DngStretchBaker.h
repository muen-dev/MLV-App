#ifndef DNGSTRETCHBAKER_H
#define DNGSTRETCHBAKER_H

#include <QString>

/* Bakes an integer horizontal stretch into an uncompressed 14-bit RGGB DNG.
 *
 * Used only for MLV Bridge's explicit raw "bake stretch" option. Each Bayer
 * colour plane is linearly resampled 3x (or another integer factor), and the
 * result is written back as a valid 2x2 RGGB DNG with DefaultScale 1:1.
 * Resolve ignores DNG DefaultScale for PAR, so baking makes the wider raster
 * explicit and removes the manual Clip Attributes step. */
class DngStretchBaker
{
public:
    static bool bakeFile(const QString &dngPath, int factorX, QString *error = nullptr);

private:
    DngStretchBaker() = delete;
};

#endif // DNGSTRETCHBAKER_H

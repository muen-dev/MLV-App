#ifndef HEADLESSCDNGEXPORT_H
#define HEADLESSCDNGEXPORT_H

#include <QString>

#include "BatchTypes.h"
#include "../mlv_include.h"

/* CinemaDNG export used by MLV App's command-line mode.
 *
 * This follows the same per-frame path as the GUI's CinemaDNG export
 * (AMaZE warm-up, raw fixes, DNG header + raw data) but has no dialogs or
 * other GUI dependencies. The GUI's startExportCdng() stays unchanged. */
class HeadlessCdngExport
{
public:
    /* rawState: 0 = uncompressed DNG, 1 = lossless DNG.
     * cutIn is 1-based and inclusive; cutOut is 1-based and inclusive. */
    static ProcessResult exportClip(mlvObject_t *mlvObject,
                                    const QString &outputRoot,
                                    const QString &clipBaseName,
                                    uint32_t cutIn,
                                    uint32_t cutOut,
                                    double stretchX,
                                    double stretchY,
                                    bool audioExport,
                                    bool rawFixEnabled,
                                    int rawState = 0);

private:
    HeadlessCdngExport() = delete;
};

#endif // HEADLESSCDNGEXPORT_H

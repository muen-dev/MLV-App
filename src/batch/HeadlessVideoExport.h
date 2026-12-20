#ifndef HEADLESSVIDEOEXPORT_H
#define HEADLESSVIDEOEXPORT_H

#include <QString>
#include <cstdint>

#include "../mlv_include.h"

struct VideoProcessResult
{
    bool success = false;
    int framesExported = 0;
    int framesSkipped = 0;
    double elapsedSeconds = 0.0;
    QString outputFile;
    QString errorMessage;
};

/* Processed, no-GUI export through MLV App's own frame processor.
 * Frames are piped to a bundled/system ffmpeg as ProRes 4444 with the chosen
 * MLV App Profile Preset already applied by MLV App (not a fake metadata tag). */
class HeadlessVideoExport
{
public:
    static VideoProcessResult exportClip(mlvObject_t *mlvObject,
                                         processingObject_t *processingObject,
                                         const QString &outputRoot,
                                         const QString &clipBaseName,
                                         uint32_t cutIn,
                                         uint32_t cutOut,
                                         double stretchX,
                                         double stretchY,
                                         int profileIndex);

private:
    HeadlessVideoExport() = delete;
};

#endif // HEADLESSVIDEOEXPORT_H

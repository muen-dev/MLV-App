#ifndef HEADLESSTHUMBNAIL_H
#define HEADLESSTHUMBNAIL_H

#include <QString>

/* One-frame MLV App preview used by MLV Bridge's clip picker.
 *
 * Opens the clip in preview mode, processes the first frame with the chosen
 * MLV App image profile, applies the auto-detected readout stretch, and saves
 * a small JPEG. Prints machine-readable metadata for the panel. */
class HeadlessThumbnail
{
public:
    static int generate(const QString &inputFile,
                        const QString &outputFile,
                        int maxWidth = 480,
                        int profileIndex = 1);

private:
    HeadlessThumbnail() = delete;
};

#endif // HEADLESSTHUMBNAIL_H

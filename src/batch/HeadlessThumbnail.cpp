#include "HeadlessThumbnail.h"
#include "BatchLogger.h"

#include "../mlv_include.h"

#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QThread>

#include <cmath>
#include <vector>

int HeadlessThumbnail::generate(const QString &inputFile,
                                const QString &outputFile,
                                int maxWidth,
                                int profileIndex)
{
    const QString input = QFileInfo( inputFile ).absoluteFilePath();
    const QString output = QFileInfo( outputFile ).absoluteFilePath();

    if( maxWidth < 64 ) maxWidth = 64;
    if( maxWidth > 1600 ) maxWidth = 1600;
    if( profileIndex < 0 || profileIndex > 12 )
    {
        BatchLogger::err( QStringLiteral( "[THUMB] ERROR profile index out of range: %1\n" ).arg( profileIndex ) );
        return 2;
    }
    if( !QFileInfo::exists( input ) )
    {
        BatchLogger::err( QStringLiteral( "[THUMB] ERROR input does not exist: %1\n" ).arg( input ) );
        return 2;
    }

    int err = 0;
    char errMsg[512] = { 0 };
#ifdef Q_OS_UNIX
    QByteArray inputBytes = input.toUtf8();
#else
    QByteArray inputBytes = input.toLocal8Bit();
#endif
    /* Full open so the clip index is available for total frame count/duration.
     * Preview-only open reports just the first frame and is too thin for the
     * panel's clip metadata. The processing still renders only frame 0. */
    mlvObject_t *mlv = initMlvObjectWithClip( inputBytes.data(), MLV_OPEN_FULL, &err, errMsg );
    if( err || !mlv )
    {
        BatchLogger::err( QStringLiteral( "[THUMB] ERROR open %1: %2\n" )
                              .arg( input, QString::fromUtf8( errMsg ).trimmed() ) );
        if( mlv ) freeMlvObject( mlv );
        return 3;
    }

    processingObject_t *processing = initProcessingObject();
    if( !processing )
    {
        freeMlvObject( mlv );
        BatchLogger::err( QStringLiteral( "[THUMB] ERROR could not allocate processing object\n" ) );
        return 3;
    }
    processingSetImageProfile( processing, profileIndex );
    setMlvProcessing( mlv, processing );
    disableMlvCaching( mlv );
    setMlvCpuCores( mlv, QThread::idealThreadCount() );

    const int width = getMlvWidth( mlv );
    const int height = getMlvHeight( mlv );
    const uint32_t frames = getMlvFrames( mlv );
    const double fps = getMlvFramerate( mlv );
    const float ratio = getMlvAspectRatio( mlv );

    if( width <= 0 || height <= 0 )
    {
        freeMlvObject( mlv );
        freeProcessingObject( processing );
        BatchLogger::err( QStringLiteral( "[THUMB] ERROR clip has no decodable frame\n" ) );
        return 4;
    }

    /* Mirror MLV App's initial auto-stretch choice, but use the same
     * horizontal-only transform that the CDNG exporter writes for 1x3. */
    double stretchX = 1.0;
    double stretchY = 1.0;
    if( ratio > 0.9f && ratio < 1.1f )
    {
        stretchY = 1.0;
    }
    else if( ratio > 1.6f && ratio < 1.7f )
    {
        stretchY = 1.6667;
    }
    else if( ratio > 2.9f && ratio < 3.1f )
    {
        stretchY = 3.0;
    }
    else if( ratio > 0.0f )
    {
        stretchX = 3.0;
    }

    const size_t pixelBytes = (size_t)width * (size_t)height * 3;
    std::vector<uint8_t> frame( pixelBytes );
    getMlvProcessedFrame8( mlv, 0, frame.data(), QThread::idealThreadCount() );

    QImage raw( frame.data(), width, height, width * 3, QImage::Format_RGB888 );
    const double displayW = width * stretchX;
    const double displayH = height * stretchY;
    const int outW = maxWidth;
    const int outH = qMax( 1, qRound( (double)maxWidth * displayH / displayW ) );
    QImage thumb = raw.scaled( outW, outH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation );

    const QDir outDir = QFileInfo( output ).absoluteDir();
    if( !outDir.exists() ) outDir.mkpath( QStringLiteral( "." ) );
    if( !thumb.save( output, "JPG", 88 ) )
    {
        freeMlvObject( mlv );
        freeProcessingObject( processing );
        BatchLogger::err( QStringLiteral( "[THUMB] ERROR could not save %1\n" ).arg( output ) );
        return 5;
    }

    BatchLogger::out( QStringLiteral( "[THUMB] FILE width=%1 height=%2 frames=%3 fps=%4 ratio=%5 profile=%6 outW=%7 outH=%8 stretchX=%9 stretchY=%10\n" )
                          .arg( width )
                          .arg( height )
                          .arg( frames )
                          .arg( fps, 0, 'f', 4 )
                          .arg( ratio, 0, 'f', 4 )
                          .arg( profileIndex )
                          .arg( outW )
                          .arg( outH )
                          .arg( stretchX, 0, 'f', 4 )
                          .arg( stretchY, 0, 'f', 4 ) );

    freeMlvObject( mlv );
    freeProcessingObject( processing );
    return 0;
}

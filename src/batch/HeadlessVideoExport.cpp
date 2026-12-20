#include "HeadlessVideoExport.h"
#include "BatchLogger.h"

#include "../mlv_include.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QThread>

#include <cmath>
#include <vector>

namespace {

const char *kProfileSlugs[13] = {
    "Standard",
    "Tonemapped",
    "Film",
    "AlexaLogC",
    "CineonLog",
    "SonySLog3",
    "Linear",
    "sRGB",
    "Rec709",
    "DaVinciWGIntermediate",
    "FujiFLog",
    "CanonLog",
    "PanasonicVLog",
};

QString findFfmpeg()
{
    const QStringList candidates = {
        qEnvironmentVariable( "MLV_FFMPEG" ),
        QCoreApplication::applicationDirPath() + QStringLiteral( "/ffmpeg" ),
        QStringLiteral( "/opt/homebrew/bin/ffmpeg" ),
        QStringLiteral( "/usr/local/bin/ffmpeg" ),
    };
    for( const QString &candidate : candidates )
    {
        if( candidate.isEmpty() ) continue;
        const QFileInfo info( candidate );
        if( info.exists() && info.isFile() && info.isExecutable() ) return info.absoluteFilePath();
    }
    return QString();
}

QString readTail(const QString &path, int limit = 3000)
{
    QFile file( path );
    if( !file.open( QIODevice::ReadOnly | QIODevice::Text ) ) return QString();
    const QByteArray tail = file.readAll().right( limit );
    return QString::fromLocal8Bit( tail ).trimmed();
}

} // namespace

VideoProcessResult HeadlessVideoExport::exportClip(mlvObject_t *mlvObject,
                                                  processingObject_t *processingObject,
                                                  const QString &outputRoot,
                                                  const QString &clipBaseName,
                                                  uint32_t cutIn,
                                                  uint32_t cutOut,
                                                  double stretchX,
                                                  double stretchY,
                                                  int profileIndex)
{
    VideoProcessResult result;
    QElapsedTimer timer;
    timer.start();

    if( !mlvObject || !processingObject )
    {
        result.errorMessage = QStringLiteral( "Missing MLV or processing object" );
        return result;
    }
    if( profileIndex < 0 || profileIndex > 12 )
    {
        result.errorMessage = QStringLiteral( "Profile Preset index out of range: %1" ).arg( profileIndex );
        return result;
    }
    if( cutIn == 0 ) cutIn = 1;
    if( cutOut == 0 ) cutOut = getMlvFrames( mlvObject );
    if( cutIn > cutOut )
    {
        result.errorMessage = QStringLiteral( "Invalid video frame range %1..%2" ).arg( cutIn ).arg( cutOut );
        return result;
    }

    const QString ffmpeg = findFfmpeg();
    if( ffmpeg.isEmpty() )
    {
        result.errorMessage = QStringLiteral(
            "ffmpeg was not found. Put ffmpeg beside the MLV App helper or set MLV_FFMPEG." );
        return result;
    }

    const QString clipDir = QDir( outputRoot ).absoluteFilePath( clipBaseName );
    if( !QDir().mkpath( clipDir ) )
    {
        result.errorMessage = QStringLiteral( "Could not create output folder: %1" ).arg( clipDir );
        return result;
    }
    const QString outputFile = QDir( clipDir ).absoluteFilePath(
        QStringLiteral( "%1_%2.mov" ).arg( clipBaseName, kProfileSlugs[profileIndex] ) );
    const QString errorLog = QDir( clipDir ).absoluteFilePath( QStringLiteral( "%1_ffmpeg.log" ).arg( clipBaseName ) );
    const QString wavPath = QDir( clipDir ).absoluteFilePath( QStringLiteral( "%1.wav" ).arg( clipBaseName ) );

    const int width = getMlvWidth( mlvObject );
    const int height = getMlvHeight( mlvObject );
    const double fps = getMlvFramerate( mlvObject );
    if( width <= 0 || height <= 0 )
    {
        result.errorMessage = QStringLiteral( "The MLV clip has no decodable frame" );
        return result;
    }

    /* Mirror HeadlessCdngExport's aspect mapping.  MLV App's auto value for
     * 1x3 is V_033 (0.3333), which means a 3x width display. */
    double displayX = stretchX > 0 ? stretchX : 1.0;
    double displayY = 1.0;
    if( stretchY > 0.0 && stretchY < 0.9 ) displayX *= 3.0;
    else if( stretchY > 1.2 && stretchY < 2.0 ) displayY = 1.6667;
    else if( stretchY >= 2.0 ) displayY = 3.0;
    if( stretchY == 1.0 ) displayY = 1.0;

    int outW = qRound( width * displayX );
    int outH = qRound( height * displayY );
    if( outW % 2 ) outW++;
    if( outH % 2 ) outH++;

    const bool hasAudio = doesMlvHaveAudio( mlvObject );
    if( hasAudio )
    {
        QFile::remove( wavPath );
#ifdef Q_OS_UNIX
        writeMlvAudioToWaveCut( mlvObject, wavPath.toUtf8().data(), cutIn, cutOut );
#else
        writeMlvAudioToWaveCut( mlvObject, wavPath.toLocal8Bit().data(), cutIn, cutOut );
#endif
    }

    /* Make MLV App's profile override the receipt's display profile for this
     * processed export. Raw CDNG export never calls this path. */
    processingSetImageProfile( processingObject, profileIndex );
    setMlvAlwaysUseAmaze( mlvObject );

    QStringList args;
    args << "-hide_banner" << "-loglevel" << "error" << "-y"
         << "-f" << "rawvideo"
         << "-pix_fmt" << "rgb48le"
         << "-s" << QStringLiteral( "%1x%2" ).arg( width ).arg( height )
         << "-r" << QString::number( fps, 'f', 6 )
         << "-i" << "-";
    if( hasAudio ) args << "-i" << wavPath;
    args << "-vf" << QStringLiteral( "scale=%1:%2:flags=lanczos,setsar=1" ).arg( outW ).arg( outH )
         << "-c:v" << "prores_ks"
         << "-profile:v" << "4"
         << "-pix_fmt" << "yuv444p12le"
         << "-qscale:v" << "9"
         << "-movflags" << "+faststart";
    if( hasAudio ) args << "-map" << "0:v:0" << "-map" << "1:a:0" << "-c:a" << "pcm_s16le";
    else args << "-an";
    args << outputFile;

    QProcess ffmpegProc;
    ffmpegProc.setProgram( ffmpeg );
    ffmpegProc.setArguments( args );
    ffmpegProc.setStandardOutputFile( QProcess::nullDevice() );
    ffmpegProc.setStandardErrorFile( errorLog );
    ffmpegProc.start();
    if( !ffmpegProc.waitForStarted( 15000 ) )
    {
        result.errorMessage = QStringLiteral( "Could not start ffmpeg: %1" ).arg( ffmpegProc.errorString() );
        return result;
    }

    BatchLogger::out( QStringLiteral( "[BATCH] VIDEO profile=%1 dimensions=%2x%3 frames=%4 fps=%5\n" )
                          .arg( profileIndex )
                          .arg( outW )
                          .arg( outH )
                          .arg( cutOut - cutIn + 1 )
                          .arg( fps, 0, 'f', 4 ) );

    const size_t bytesPerFrame = (size_t)width * (size_t)height * 3 * sizeof( uint16_t );
    std::vector<uint16_t> frame( bytesPerFrame / sizeof( uint16_t ) );
    uint32_t completed = 0;
    const uint32_t total = cutOut - cutIn + 1;
    const uint32_t progressStep = qMax( 1u, total / 50u );

    for( uint32_t frameIndex = cutIn - 1; frameIndex < cutOut; ++frameIndex )
    {
        if( ffmpegProc.state() != QProcess::Running )
        {
            result.errorMessage = QStringLiteral( "ffmpeg stopped early: %1" ).arg( readTail( errorLog ) );
            break;
        }
        getMlvProcessedFrame16( mlvObject, frameIndex, frame.data(), QThread::idealThreadCount() );

        const char *data = reinterpret_cast<const char *>( frame.data() );
        qint64 remaining = (qint64)bytesPerFrame;
        while( remaining > 0 && ffmpegProc.state() == QProcess::Running )
        {
            const qint64 accepted = ffmpegProc.write( data, remaining );
            if( accepted < 0 )
            {
                result.errorMessage = QStringLiteral( "Could not write frame to ffmpeg: %1" ).arg( ffmpegProc.errorString() );
                break;
            }
            data += accepted;
            remaining -= accepted;
            if( remaining > 0 )
            {
                if( ffmpegProc.bytesToWrite() > 16 * 1024 * 1024 ) ffmpegProc.waitForBytesWritten( 30000 );
                else QCoreApplication::processEvents();
            }
            if( accepted == 0 && !ffmpegProc.waitForBytesWritten( 30000 ) )
            {
                result.errorMessage = QStringLiteral( "ffmpeg stopped accepting frames: %1" ).arg( readTail( errorLog ) );
                break;
            }
        }
        if( !result.errorMessage.isEmpty() ) break;

        completed++;
        if( completed % progressStep == 0 || completed == total )
        {
            BatchLogger::out( QStringLiteral( "[BATCH] VIDEO PROGRESS frame=%1 total=%2\n" )
                                  .arg( completed ).arg( total ) );
        }
    }

    ffmpegProc.closeWriteChannel();
    if( !ffmpegProc.waitForFinished( -1 ) )
    {
        if( result.errorMessage.isEmpty() ) result.errorMessage = QStringLiteral( "ffmpeg did not finish: %1" ).arg( ffmpegProc.errorString() );
        ffmpegProc.kill();
        ffmpegProc.waitForFinished( 5000 );
    }
    if( result.errorMessage.isEmpty() && ( ffmpegProc.exitStatus() != QProcess::NormalExit || ffmpegProc.exitCode() != 0 ) )
    {
        result.errorMessage = QStringLiteral( "ffmpeg failed (exit %1): %2" ).arg( ffmpegProc.exitCode() ).arg( readTail( errorLog ) );
    }
    const QFileInfo outputInfo( outputFile );
    if( result.errorMessage.isEmpty() && ( !outputInfo.exists() || outputInfo.size() <= 0 ) )
    {
        result.errorMessage = QStringLiteral( "ffmpeg did not write %1: %2" ).arg( outputFile, readTail( errorLog ) );
    }

    if( result.errorMessage.isEmpty() )
    {
        result.success = true;
        result.framesExported = (int)completed;
        result.outputFile = outputFile;
        if( hasAudio ) QFile::remove( wavPath );
        QFile::remove( errorLog );
        BatchLogger::out( QStringLiteral( "[BATCH] VIDEO FILE path=%1 frames=%2 profile=%3\n" )
                              .arg( outputFile ).arg( completed ).arg( profileIndex ) );
    }
    else
    {
        result.framesSkipped = (int)(total - completed);
        QFile::remove( outputFile );
        BatchLogger::err( QStringLiteral( "[BATCH] VIDEO ERROR %1: %2\n" ).arg( clipBaseName, result.errorMessage ) );
    }
    result.elapsedSeconds = timer.elapsed() / 1000.0;
    return result;
}

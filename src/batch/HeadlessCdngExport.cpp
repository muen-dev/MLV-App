#include "HeadlessCdngExport.h"
#include "BatchLogger.h"
#include "BatchContext.h"
#include "DngStretchBaker.h"

#include "../../platform/qt/StretchFactors.h"
/* SystemMemory.h defines a non-inline function; rename its copy here so it
 * does not collide with the one already compiled into MainWindow.cpp. */
#define getMemorySize getMemorySizeHeadlessCdng
#include "../../platform/qt/SystemMemory.h"
#undef getMemorySize

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QThread>

#include <atomic>
#include <cmath>
#include <cstdint>

namespace {

int32_t horizontalPixelAspect(double stretch)
{
    if( stretch == STRETCH_H_125 ) return 5;
    if( stretch == STRETCH_H_133 ) return 4;
    if( stretch == STRETCH_H_150 ) return 3;
    if( stretch == STRETCH_H_167 ) return 5;
    if( stretch == STRETCH_H_175 ) return 7;
    if( stretch == STRETCH_H_180 ) return 9;
    if( stretch == STRETCH_H_200 ) return 2;
    return 1;
}

int32_t horizontalPixelAspectDenominator(double stretch)
{
    if( stretch == STRETCH_H_125 ) return 4;
    if( stretch == STRETCH_H_133 ) return 3;
    if( stretch == STRETCH_H_150 ) return 2;
    if( stretch == STRETCH_H_167 ) return 3;
    if( stretch == STRETCH_H_175 ) return 4;
    if( stretch == STRETCH_H_180 ) return 5;
    if( stretch == STRETCH_H_200 ) return 1;
    return 1;
}

} // namespace

ProcessResult HeadlessCdngExport::exportClip(mlvObject_t *mlvObject,
                                             const QString &outputRoot,
                                             const QString &clipBaseName,
                                             uint32_t cutIn,
                                             uint32_t cutOut,
                                             double stretchX,
                                             double stretchY,
                                             bool audioExport,
                                             bool rawFixEnabled,
                                             int rawState)
{
    ProcessResult result;
    QElapsedTimer timer;
    timer.start();

    if( !mlvObject )
    {
        result.errorMessage = QStringLiteral( "No MLV clip was opened" );
        return result;
    }

    const uint32_t totalFrames = getMlvFrames( mlvObject );
    if( cutIn == 0 ) cutIn = 1;
    if( cutOut == 0 || cutOut > totalFrames ) cutOut = totalFrames;
    if( cutIn > cutOut || cutOut == 0 )
    {
        result.errorMessage = QStringLiteral( "Invalid frame range (%1..%2) for clip with %3 frames" )
                                 .arg( cutIn ).arg( cutOut ).arg( totalFrames );
        result.elapsedSeconds = timer.elapsed() / 1000.0;
        return result;
    }

    mlv_clear_last_error();

    /* Use the same preview/export pipeline setup as the GUI's CDNG export. */
    setMlvAlwaysUseAmaze( mlvObject );
    llrpResetFpmStatus( mlvObject );
    llrpResetBpmStatus( mlvObject );
    llrpComputeStripesOn( mlvObject );
    mlvObject->current_cached_frame_active = 0;
    if( rawFixEnabled ) mlvObject->llrawproc->fix_raw = 1;

    QDir outRoot( outputRoot );
    const QString pathName = outRoot.absoluteFilePath( clipBaseName );
    if( !QDir().mkpath( pathName ) )
    {
        result.errorMessage = QStringLiteral( "Cannot create output folder: %1" ).arg( pathName );
        result.elapsedSeconds = timer.elapsed() / 1000.0;
        return result;
    }

    if( doesMlvHaveAudio( mlvObject ) && audioExport )
    {
        const QString wavFileName = pathName + "/" + clipBaseName + ".wav";
#ifdef Q_OS_UNIX
        writeMlvAudioToWaveCut( mlvObject, wavFileName.toUtf8().data(), cutIn, cutOut );
#else
        writeMlvAudioToWaveCut( mlvObject, wavFileName.toLocal8Bit().data(), cutIn, cutOut );
#endif
    }

    /* Pixel aspect ratio, same mapping as startExportCdng(). */
    int32_t picAR[4] = { 1, 1, 1, 1 };
    picAR[0] = horizontalPixelAspect( stretchX );
    picAR[1] = horizontalPixelAspectDenominator( stretchX );
    if( stretchY == STRETCH_V_167 )
    {
        picAR[2] = 5;
        picAR[3] = 3;
    }
    else if( stretchY == STRETCH_V_300 )
    {
        picAR[2] = 3;
        picAR[3] = 1;
    }
    else if( stretchY == STRETCH_V_033 )
    {
        picAR[2] = 1;
        picAR[3] = 1;
        picAR[0] *= 3;
    }

    /* Initialise the raw pipeline once before the parallel export, as the GUI does. */
    const size_t frameSize = (size_t)getMlvWidth( mlvObject ) * (size_t)getMlvHeight( mlvObject ) * 3;
    uint16_t *imgBuffer = (uint16_t *)malloc( frameSize * sizeof( uint16_t ) );
    if( !imgBuffer )
    {
        result.errorMessage = QStringLiteral( "Not enough memory for the export warm-up frame" );
        result.elapsedSeconds = timer.elapsed() / 1000.0;
        return result;
    }
    getMlvProcessedFrame16( mlvObject, 0, imgBuffer, QThread::idealThreadCount() );
    free( imgBuffer );

    const uint32_t start = cutIn - 1;
    const uint32_t end = cutOut;

    std::atomic<uint32_t> exportedFrames{ 0 };
    std::atomic<uint32_t> firstErrorFrame{ 0 };
    std::atomic<bool> exportError{ false };

    /* Same memory-aware worker count as the GUI's parallel export. */
    bool dualIsoProcessing = mlvObject->llrawproc->fix_raw && mlvObject->llrawproc->dual_iso > 0;
    int idealThreads = QThread::idealThreadCount();
    if( idealThreads < 1 ) idealThreads = 4;

    size_t systemRamMB = getMemorySizeHeadlessCdng() / 1024 / 1024;
    size_t exportRamBudgetMB = systemRamMB / 4;
    size_t pixels = (size_t)getMlvWidth( mlvObject ) * (size_t)getMlvHeight( mlvObject );
    size_t frameMemMB = dualIsoProcessing
        ? ( ( pixels * 48 ) / ( 1024 * 1024 ) + 16 )
        : ( ( pixels * 6 ) / ( 1024 * 1024 ) + 8 );
    int ramSafeThreads = (int)( exportRamBudgetMB / ( frameMemMB > 0 ? frameMemMB : 1 ) );
    int cDngThreads = ramSafeThreads;
    if( cDngThreads > idealThreads ) cDngThreads = idealThreads;
    if( cDngThreads < 1 ) cDngThreads = 1;
    if( dualIsoProcessing )
    {
        int dualIsoCap = ( systemRamMB <= 8192 ) ? 4 : 8;
        if( cDngThreads > dualIsoCap ) cDngThreads = dualIsoCap;
    }

    BatchLogger::out( QStringLiteral( "[BATCH] EXPORT %1 frames=%2 output=%3\n" )
                          .arg( clipBaseName )
                          .arg( cutOut - cutIn + 1 )
                          .arg( pathName ) );

    QString propertiesFile = QDir::tempPath() + "/mlv-dng-params.txt";

    #pragma omp parallel for schedule(dynamic) num_threads(cDngThreads)
    for( uint32_t frame = start; frame < end; frame++ )
    {
        if( exportError.load() )
            continue;

        dngObject_t *cinemaDng = initDngObject( mlvObject, rawState, getMlvFramerate( mlvObject ), picAR );
        if( !cinemaDng )
        {
            exportError = true;
            firstErrorFrame = getMlvFrameNumber( mlvObject, frame );
            continue;
        }

        const QString dngName = QStringLiteral( "%1_%2.dng" )
                                    .arg( clipBaseName )
                                    .arg( getMlvFrameNumber( mlvObject, frame ), 6, 10, QChar( '0' ) );
        const QString dngPath = pathName + "/" + dngName;

#ifdef Q_OS_UNIX
        int error = saveDngFrame( mlvObject, cinemaDng, frame,
                                  dngPath.toUtf8().data(), propertiesFile.toUtf8().data() );
#else
        int error = saveDngFrame( mlvObject, cinemaDng, frame,
                                  dngPath.toLocal8Bit().data(), propertiesFile.toLocal8Bit().data() );
#endif
        freeDngObject( cinemaDng );

        if( error )
        {
            exportError = true;
            firstErrorFrame = getMlvFrameNumber( mlvObject, frame );
        }
        else
        {
            exportedFrames++;
        }
    }

    result.framesExported = (int)exportedFrames.load();
    result.elapsedSeconds = timer.elapsed() / 1000.0;

    if( exportError.load() )
    {
        char errBuf[512] = { 0 };
        mlv_get_last_error_copy( errBuf, sizeof( errBuf ) );
        QString detail = QString::fromUtf8( errBuf ).trimmed();
        result.errorMessage = detail.isEmpty()
            ? QStringLiteral( "Error exporting frame %1" ).arg( firstErrorFrame.load() )
            : QStringLiteral( "Error exporting frame %1: %2" ).arg( firstErrorFrame.load() ).arg( detail );
        result.success = false;
    }
    else
    {
        result.success = true;
        BatchLogger::out( QStringLiteral( "[BATCH] EXPORTED %1 frames=%2 elapsed=%3\n" )
                              .arg( clipBaseName )
                              .arg( result.framesExported )
                              .arg( result.elapsedSeconds, 0, 'f', 1 ) );

        if( BatchContext::bakeStretchEnabled() )
        {
            bool vertical = false;
            double horizontal = stretchX > 0 ? stretchX : 1.0;
            if( std::fabs( stretchY - STRETCH_V_033 ) < 0.001 ) horizontal *= 3.0;
            else if( stretchY > 1.2 ) vertical = true;
            const double rounded = std::round( horizontal );
            const int factor = int( rounded );
            if( vertical || factor < 1 || std::fabs( horizontal - rounded ) > 0.001 )
            {
                result.success = false;
                result.errorMessage = QStringLiteral(
                    "--bake-stretch supports horizontal integer stretch only (got factor %1, verticalY %2)" )
                    .arg( horizontal, 0, 'f', 4 ).arg( stretchY, 0, 'f', 4 );
                return result;
            }
            if( factor > 1 )
            {
                BatchLogger::out( QStringLiteral( "[BATCH] BAKE %1 frames=%2 factor=%3\n" )
                                      .arg( clipBaseName ).arg( cutOut - cutIn + 1 ).arg( factor ) );
                for( uint32_t frame = start; frame < end; ++frame )
                {
                    const QString dngPath = pathName + "/" + QStringLiteral( "%1_%2.dng" )
                        .arg( clipBaseName )
                        .arg( getMlvFrameNumber( mlvObject, frame ), 6, 10, QChar( '0' ) );
                    QString bakeError;
                    if( !DngStretchBaker::bakeFile( dngPath, factor, &bakeError ) )
                    {
                        result.success = false;
                        result.errorMessage = bakeError;
                        return result;
                    }
                }
            }
        }
    }

    return result;
}

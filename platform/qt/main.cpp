/*!
 * \file main.cpp
 * \author masc4ii
 * \copyright 2017
 * \brief The main... the start of the horror
 */

#include "MainWindow.h"
#include "MyApplication.h"
#include "../../src/batch/BatchContext.h"
#include "../../src/batch/BatchRunner.h"
#include "../../src/batch/BatchLogger.h"
#include "../../src/batch/HeadlessThumbnail.h"
#include "../../src/batch/DngStretchBaker.h"

#include <QCommandLineParser>
#include <QTextStream>
#include <cstring>

/* Raw argv scan for headless modes BEFORE QApplication is constructed.
 * QCommandLineParser needs QApplication, but we need to know the
 * mode early to skip MainWindow creation entirely in batch mode. */
static bool hasBatchFlag(int argc, char *argv[])
{
    for (int i = 1; i < argc; ++i)
    {
        if (std::strcmp(argv[i], "--batch") == 0 ||
            std::strcmp(argv[i], "--thumbnail") == 0 ||
            std::strcmp(argv[i], "--bake-dng") == 0) return true;
    }
    return false;
}

static int runBatch(QCoreApplication &app)
{
    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("MLVApp headless mode — Cinema DNG export and thumbnails"));

    /* Do NOT call parser.addHelpOption() — on Windows/Qt it triggers a
     * QMessageBox.  We handle -h/--help manually below. */
    QCommandLineOption helpOpt(
        QStringList() << QStringLiteral("h") << QStringLiteral("help"),
        QStringLiteral("Show this help text and exit."));
    parser.addOption(helpOpt);

    /* --batch is already consumed by hasBatchFlag(); add it here so
     * QCommandLineParser doesn't complain about an unknown option. */
    QCommandLineOption batchOpt(
        QStringLiteral("batch"),
        QStringLiteral("Run in headless batch export mode."));
    parser.addOption(batchOpt);

    QCommandLineOption thumbnailOpt(
        QStringLiteral("thumbnail"),
        QStringLiteral("Generate one JPEG preview for an MLV file."));
    parser.addOption(thumbnailOpt);

    QCommandLineOption inputOpt(
        QStringList() << QStringLiteral("i") << QStringLiteral("input"),
        QStringLiteral("Input MLV file (or folder for batch mode)."),
        QStringLiteral("path"));
    parser.addOption(inputOpt);

    QCommandLineOption outputOpt(
        QStringList() << QStringLiteral("o") << QStringLiteral("output"),
        QStringLiteral("Output folder for DNGs, or JPEG path for --thumbnail."),
        QStringLiteral("path"));
    parser.addOption(outputOpt);

    QCommandLineOption skipErrorsOpt(
        QStringLiteral("skip-errors"),
        QStringLiteral("Continue with remaining clips after a failure."));
    parser.addOption(skipErrorsOpt);

    QCommandLineOption logOpt(
        QStringLiteral("log"),
        QStringLiteral("Mirror log output to file."),
        QStringLiteral("file"));
    parser.addOption(logOpt);

    QCommandLineOption verboseOpt(
        QStringLiteral("verbose"),
        QStringLiteral("Reserved for detailed logging (currently unused)."));
    parser.addOption(verboseOpt);

    QCommandLineOption receiptOpt(
        QStringList() << QStringLiteral("r") << QStringLiteral("receipt"),
        QStringLiteral("Apply .marxml receipt settings to export."),
        QStringLiteral("file"));
    parser.addOption(receiptOpt);

    QCommandLineOption defaultReceiptOpt(
        QStringLiteral("default-receipt"),
        QStringLiteral("Use the GUI-configured default receipt."));
    parser.addOption(defaultReceiptOpt);

    QCommandLineOption resumeOpt(
        QStringLiteral("resume"),
        QStringLiteral("Skip clips whose DNG output already matches expected frame count."));
    parser.addOption(resumeOpt);

    QCommandLineOption widthOpt(
        QStringLiteral("width"),
        QStringLiteral("Thumbnail width in pixels."),
        QStringLiteral("pixels"),
        QStringLiteral("480"));
    parser.addOption(widthOpt);

    QCommandLineOption profileOpt(
        QStringLiteral("profile"),
        QStringLiteral("MLV App profile index for the thumbnail (1 = Tonemapped)."),
        QStringLiteral("index"),
        QStringLiteral("1"));
    parser.addOption(profileOpt);

    QCommandLineOption videoOpt(
        QStringLiteral("export-video"),
        QStringLiteral("Export processed ProRes 4444 with an MLV App Profile Preset."));
    parser.addOption(videoOpt);

    QCommandLineOption presetOpt(
        QStringLiteral("preset"),
        QStringLiteral("MLV App profile index for --export-video (0-12)."),
        QStringLiteral("index"),
        QStringLiteral("1"));
    parser.addOption(presetOpt);

    QCommandLineOption bakeStretchOpt(
        QStringLiteral("bake-stretch"),
        QStringLiteral("Bake the horizontal readout stretch into uncompressed 14-bit RGGB DNG pixels."));
    parser.addOption(bakeStretchOpt);

    QCommandLineOption bakeDngOpt(
        QStringLiteral("bake-dng"),
        QStringLiteral("Bake an existing uncompressed 14-bit RGGB DNG into a wider square-pixel DNG (test/repair helper)."),
        QStringLiteral("path"));
    parser.addOption(bakeDngOpt);

    QCommandLineOption bakeFactorOpt(
        QStringLiteral("bake-factor"),
        QStringLiteral("Horizontal factor for --bake-dng (default 3)."),
        QStringLiteral("factor"),
        QStringLiteral("3"));
    parser.addOption(bakeFactorOpt);

    parser.process(app);

    /* Init log file mirror as early as possible so that --help and
     * missing-arg errors are captured in the log file too. */
    QString logPath = parser.value(logOpt);
    BatchLogger::init(logPath);

    /* --help: print to stdout (+ log), exit 0.  No QMessageBox. */
    if( parser.isSet(helpOpt) )
    {
        BatchLogger::out(parser.helpText() + QStringLiteral("\n"));
        BatchLogger::shutdown();
        return 0;
    }

    if( parser.isSet(bakeDngOpt) )
    {
        bool factorOk = false;
        const int factor = parser.value(bakeFactorOpt).toInt(&factorOk);
        if( !factorOk || factor < 2 )
        {
            BatchLogger::err(QStringLiteral("[BAKE] ERROR: --bake-factor must be 2 or more.\n"));
            BatchLogger::shutdown();
            return 2;
        }
        QString error;
        if( !DngStretchBaker::bakeFile(parser.value(bakeDngOpt), factor, &error) )
        {
            BatchLogger::err(error + QStringLiteral("\n"));
            BatchLogger::shutdown();
            return 1;
        }
        BatchLogger::shutdown();
        return 0;
    }

    if( parser.isSet(thumbnailOpt) )
    {
        if( !parser.isSet(inputOpt) || !parser.isSet(outputOpt) )
        {
            BatchLogger::err(QStringLiteral("[THUMB] ERROR: --input and --output are required.\n\n"));
            BatchLogger::err(parser.helpText() + QStringLiteral("\n"));
            BatchLogger::shutdown();
            return 2;
        }
        const int width = parser.value(widthOpt).toInt();
        const int profile = parser.value(profileOpt).toInt();
        const int code = HeadlessThumbnail::generate(parser.value(inputOpt),
                                                     parser.value(outputOpt),
                                                     width > 0 ? width : 480,
                                                     profile);
        BatchLogger::shutdown();
        return code;
    }

    /* --input and --output are required in batch mode */
    if( !parser.isSet(inputOpt) || !parser.isSet(outputOpt) )
    {
        BatchLogger::err(QStringLiteral("[BATCH] ERROR: --input and --output are required.\n\n"));
        BatchLogger::err(parser.helpText() + QStringLiteral("\n"));
        BatchLogger::shutdown();
        return 2;
    }

    QString inputPath   = parser.value(inputOpt);
    QString outputPath  = parser.value(outputOpt);
    bool skipErrors     = parser.isSet(skipErrorsOpt);
    bool verbose        = parser.isSet(verboseOpt);
    QString receiptPath     = parser.value(receiptOpt);
    bool useDefaultReceipt  = parser.isSet(defaultReceiptOpt);

    bool resume         = parser.isSet(resumeOpt);
    bool videoExport    = parser.isSet(videoOpt);
    const int videoPreset = parser.value(presetOpt).toInt();
    const bool bakeStretch = parser.isSet(bakeStretchOpt);

    if( videoExport && ( videoPreset < 0 || videoPreset > 12 ) )
    {
        BatchLogger::err(QStringLiteral("[BATCH] ERROR: --preset must be between 0 and 12.\n"));
        BatchLogger::shutdown();
        return 2;
    }

    /* Store in BatchContext for global access */
    BatchContext::setBatchMode(true);
    BatchContext::setSkipErrors(skipErrors);
    BatchContext::setVerbose(verbose);
    BatchContext::setLogPath(logPath);
    BatchContext::setReceiptPath(receiptPath);
    BatchContext::setUseDefaultReceipt(useDefaultReceipt);
    BatchContext::setResumeEnabled(resume);
    BatchContext::setVideoExportEnabled(videoExport);
    BatchContext::setVideoPresetIndex(videoPreset);
    BatchContext::setBakeStretchEnabled(bakeStretch);

    int exitCode = BatchRunner::run(inputPath, outputPath);
    BatchLogger::shutdown();
    return exitCode;
}

int main(int argc, char *argv[])
{
    bool batch = hasBatchFlag(argc, argv);

    MyApplication a(argc, argv);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    a.setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
#ifdef Q_OS_WIN
    a.setAttribute(Qt::AA_Use96Dpi);
#endif

    if (batch)
    {
        /* Batch mode — no GUI window, but QApplication stays alive
         * because internal export code may touch widgets/fonts. */
        a.setQuitOnLastWindowClosed(false);
        return runBatch(a);
    }

    /* Normal GUI mode — unchanged */
    MainWindow w(argc, argv);
    w.show();

    return a.exec();
}

#include "core/backend.h"
#include "core/queue.h"
#include "core/quicknotify.h"
#include "ui/dialog.h"
#include <QApplication>
#include <algorithm>
#include <QCommandLineParser>
#include <QDir>
#include <QFileInfo>
#include <QMessageBox>
#include <QSet>
#include <QSettings>
#include <memory>
#include <QTextStream>
#include <QUrl>
#include <KIO/StatJob>
namespace {
QString localPath(const QString &argument,QString &error){
    if(argument.startsWith(QStringLiteral("desktop:/"))||argument.startsWith(QStringLiteral("file:/"))){
        const auto url=QUrl::fromEncoded(argument.toUtf8(),QUrl::TolerantMode);
        if(!url.isValid()){error=QStringLiteral("Invalid file URL.");return {};}
        QUrl local=url;
        if(url.scheme()==QStringLiteral("desktop")){
            auto *job=KIO::mostLocalUrl(url,KIO::HideProgressInfo);
            if(!job->exec()){error=job->errorString();return {};}
            local=job->mostLocalUrl();
        }
        if(!local.isLocalFile()||(!local.host().isEmpty()&&local.host()!=QStringLiteral("localhost"))){error=QStringLiteral("Only local files are supported.");return {};}
        return QFileInfo(local.toLocalFile()).absoluteFilePath();
    }
    // A native absolute/relative path need not be a valid URI.
    const auto url=QUrl(argument);
    if(!argument.startsWith('/')&&argument.contains(QStringLiteral("://"))&&!url.scheme().isEmpty()){
        error=QStringLiteral("Only local files are supported.");return {};
    }
    return QFileInfo(argument).absoluteFilePath();
}
void reportError(const QString &error,bool quiet){
    QTextStream(stderr)<<error<<Qt::endl;
    if(!quiet)QMessageBox::critical(nullptr,QStringLiteral("KConvert"),error);
}
}
int main(int argc,char **argv){
    QApplication app(argc,argv);
    app.setQuitOnLastWindowClosed(false);
    // KIO jobs use event-loop lockers. Completing URL resolution must not
    // quit the application before the conversion dialog or queue starts.
    app.setQuitLockEnabled(false);
    app.setApplicationName(QStringLiteral("KConvert"));
    app.setOrganizationName(QStringLiteral("KConvert"));
    app.setOrganizationDomain(QStringLiteral("kconvert.org"));
    app.setApplicationVersion(QString::fromLatin1(KCONVERT_VERSION));
    app.setDesktopFileName(QStringLiteral("org.kconvert.KConvert"));
    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("Local file conversion for KDE Plasma and Dolphin."));
    parser.addHelpOption();parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("files"),QStringLiteral("Files or local file URLs."),QStringLiteral("[files...]"));
    const QCommandLineOption format(QStringList{QStringLiteral("f"),QStringLiteral("format")},QStringLiteral("Preselect an output format (e.g. jpeg, mp4, pdf)."),QStringLiteral("format"));
    const QCommandLineOption quick(QStringLiteral("quick"),QStringLiteral("Convert immediately and show desktop notifications; requires --format."));
    const QCommandLineOption compressOptions(QStringLiteral("compress-options"),QStringLiteral("Open advanced target-size compression options."));
    const QCommandLineOption targetBytes(QStringLiteral("target-bytes"),QStringLiteral("Maximum output file size in bytes, per file (quick/headless)."),QStringLiteral("bytes"));
    const QCommandLineOption downscale(QStringLiteral("allow-downscale"),QStringLiteral("Permit reducing dimensions if necessary to meet the byte cap."));
    const QCommandLineOption speed(QStringLiteral("speed"),QStringLiteral("Encoder speed: fast, balanced, or quality (where supported)."),QStringLiteral("preset"));
    const QCommandLineOption headless(QStringLiteral("headless"),QStringLiteral("Convert without opening a dialog; requires --format."));
    const QCommandLineOption list(QStringLiteral("list-formats"),QStringLiteral("List the common output formats and availability for the selected files."));
    const QCommandLineOption destination(QStringList{QStringLiteral("o"),QStringLiteral("output-directory")},QStringLiteral("Destination directory (headless mode)."),QStringLiteral("directory"));
    const QCommandLineOption quality(QStringLiteral("quality"),QStringLiteral("Quality in percent, 1–100 (headless mode)."),QStringLiteral("percent"),QStringLiteral("85"));
    const QCommandLineOption strip(QStringLiteral("strip-metadata"),QStringLiteral("Do not preserve optional metadata (headless mode, where supported)."));
    parser.addOptions({format,quick,compressOptions,targetBytes,downscale,speed,headless,list,destination,quality,strip});
    parser.process(app);
    const bool quickMode=parser.isSet(quick);
    const bool quiet=parser.isSet(headless)||parser.isSet(list)||quickMode;
    std::unique_ptr<kconvert::QuickNotifications> notifications;
    if(quickMode)notifications=std::make_unique<kconvert::QuickNotifications>();
    const auto errorMessage=[&](const QString &error){
        if(notifications)notifications->showError(error);else reportError(error,quiet);
    };
    if(quickMode&&(parser.isSet(headless)||parser.isSet(list)||parser.isSet(compressOptions))){
        errorMessage(QStringLiteral("--quick cannot be combined with --headless, --list-formats or --compress-options."));return 2;
    }
    if(parser.isSet(compressOptions)&&(parser.isSet(headless)||parser.isSet(list))){
        errorMessage(QStringLiteral("--compress-options opens the optional settings window."));return 2;
    }
    if(!quickMode&&!parser.isSet(headless)&&(parser.isSet(targetBytes)||parser.isSet(downscale)||parser.isSet(speed))){
        errorMessage(QStringLiteral("Use --quick/--headless for command-line compression, or --compress-options for settings."));return 2;
    }
    QStringList sources;
    QSet<QString> seen;
    for(const auto &arg:parser.positionalArguments()){
        QString error;const QString source=localPath(arg,error);QFileInfo info(source);
        if(!error.isEmpty()||!info.isFile()||!info.isReadable()){
            errorMessage(error.isEmpty()?QStringLiteral("Cannot read selected file: ")+arg:error);return 2;
        }
        if(!seen.contains(source)){sources<<source;seen.insert(source);}
    }
    if(!quiet) return kconvert::runDialog(sources,parser.value(format),parser.isSet(compressOptions));
    if(sources.isEmpty()){errorMessage(QStringLiteral("At least one input file is required."));return 2;}
    // An exact menu format ID means we need only discover that encoder.
    // Generic format listing and advanced options still enumerate all choices.
    auto hint=parser.value(format).trimmed().toLower();
    if(parser.isSet(list)||!hint.contains(QLatin1Char(':')))hint.clear();
    else if(hint.endsWith(QStringLiteral(":jpg")))hint.chop(3),hint+=QStringLiteral("jpeg");
    // For command-line aliases, discover the appropriate family before matching.
    auto available=kconvert::commonFormats(sources,hint);
    if(parser.isSet(list)){
        QTextStream out(stdout);
        for(const auto &f:available) out<<f.id<<'\t'<<f.label<<'\t'<<(f.available?QStringLiteral("available"):f.unavailableReason)<<Qt::endl;
        return available.isEmpty()?2:0;
    }
    const auto key=kconvert::normalizedPresetId(parser.value(format),available);
    const auto matched=std::find_if(available.cbegin(),available.cend(),[&](const auto &f){return f.id==key;});
    const auto chosen=matched;
    if(key.isEmpty()||chosen==available.cend()||!chosen->available){
        errorMessage(chosen==available.cend()?QStringLiteral("The requested output format is not supported for these files. Choose Convert with options to see available formats."):chosen->unavailableReason);return 2;
    }
    kconvert::Options options;
    QStringList quickWarnings;
    if(parser.isSet(targetBytes)){
        bool parsed=false;options.targetBytes=parser.value(targetBytes).toLongLong(&parsed);
        if(!parsed||options.targetBytes<=0||options.targetBytes>kconvert::MaxTargetBytes){
            errorMessage(QStringLiteral("Target size must be an integer from 1 to 1000000000000 bytes."));return 2;
        }
        if(!chosen->sizeTarget){errorMessage(QStringLiteral("A strict target size is not supported for this format."));return 2;}
    }
    if(parser.isSet(downscale)){
        if(options.targetBytes<=0||!chosen->sizeTargetDownscale){
            errorMessage(QStringLiteral("Downscaling requires a supported target-size conversion."));return 2;
        }
        options.allowDownscale=true;
    }
    if(quickMode){
        // Only an explicit action in the settings window can set quick defaults.
        // Named presets and normal conversions never affect this mode implicitly.
        QSettings settings;
        settings.beginGroup(QStringLiteral("QuickDefaults"));
        settings.beginGroup(chosen->id);
        if(settings.value(QStringLiteral("enabled"),false).toBool()){
            if(chosen->quality)options.quality=qBound(1,settings.value(QStringLiteral("quality"),85).toInt(),100);
            if(chosen->resize){
                options.width=qBound(0,settings.value(QStringLiteral("width"),0).toInt(),32768);
                options.height=qBound(0,settings.value(QStringLiteral("height"),0).toInt(),32768);
            }
            if(chosen->metadata)options.keepMetadata=settings.value(QStringLiteral("keepMetadata"),true).toBool();
            if(chosen->bitrate)options.bitrateKbps=qBound(0,settings.value(QStringLiteral("bitrateKbps"),0).toInt(),100000);
            const auto savedCodec=settings.value(QStringLiteral("codec")).toString();
            if(chosen->codec&&chosen->codecs.contains(savedCodec))options.codec=savedCodec;
            else if(!savedCodec.isEmpty())quickWarnings<<QStringLiteral("Saved codec unavailable; default codec used.");
            if(chosen->speedControl){
                const auto savedSpeed=settings.value(QStringLiteral("speedPreset"),QStringLiteral("balanced")).toString();
                if(savedSpeed==QStringLiteral("fast")||savedSpeed==QStringLiteral("quality"))options.speedPreset=savedSpeed;
            }
            if(settings.value(QStringLiteral("hardwareAcceleration"),false).toBool()){
                // The exact-target fast path deliberately does not probe GPU
                // encoders. Make that expensive probe only after explicit opt-in.
                if(options.targetBytes){
                    quickWarnings<<QStringLiteral("Target-size conversion uses predictable software encoding.");
                }else {
                    const auto full=kconvert::commonFormats(sources);
                    const auto hw=std::find_if(full.cbegin(),full.cend(),[&](const auto &f){return f.id==chosen->id;});
                    if(hw!=full.cend()&&hw->acceleration)options.hardwareAcceleration=true;
                    else quickWarnings<<QStringLiteral("Hardware acceleration unavailable for these settings; using software encoding.");
                }
            }
            // In target-size mode bitrate is derived from the exact byte budget.
            if(options.targetBytes>0)options.bitrateKbps=0;
        }
    }
    if(!quickMode||parser.isSet(quality)){
        bool ok=false;options.quality=parser.value(quality).toInt(&ok);
        if(!ok||options.quality<1||options.quality>100){errorMessage(QStringLiteral("Quality must be between 1 and 100."));return 2;}
    }
    if(parser.isSet(strip))options.keepMetadata=false;
    if(parser.isSet(speed)){
        options.speedPreset=parser.value(speed).trimmed().toLower();
        if((options.speedPreset!=QStringLiteral("fast")&&options.speedPreset!=QStringLiteral("balanced")&&options.speedPreset!=QStringLiteral("quality"))||
           (!chosen->speedControl&&options.speedPreset!=QStringLiteral("balanced"))){
            errorMessage(QStringLiteral("Choose a supported speed preset: fast, balanced, or quality."));return 2;
        }
    }
    kconvert::ConversionQueue queue;
    QObject::connect(&queue,&kconvert::ConversionQueue::logMessage,&app,[](const QString &message){QTextStream(stderr)<<message<<Qt::endl;});
    QObject::connect(&queue,&kconvert::ConversionQueue::itemFinished,&app,[](int,int,const QString &source,const QString &output,const QString &error){
        if(error.isEmpty())QTextStream(stdout)<<output<<Qt::endl;
        else QTextStream(stderr)<<source<<QStringLiteral(": ")<<error<<Qt::endl;
    });
    QObject::connect(&queue,&kconvert::ConversionQueue::finished,&app,[&app](int,int failed,int cancelled){app.exit(failed||cancelled?1:0);});
    if(notifications){
        notifications->attach(&queue,static_cast<int>(sources.size()),options.targetBytes);
        for(const auto &warning:quickWarnings)notifications->addWarning(warning);
    }
    queue.start(sources,*chosen,options,parser.value(destination));
    return app.exec();
}

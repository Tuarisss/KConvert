#include "core/queue.h"
#include <QFile>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <algorithm>
#include <exception>
#include <cerrno>
#include <cstring>
#include <csignal>
#include <unistd.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <linux/fs.h>
namespace kconvert {
namespace {
QString systemError(int e) {return QString::fromLocal8Bit(std::strerror(e));}
// A same-filesystem no-replace publish operation. Never use a check followed by
// POSIX rename(), which could silently replace a concurrent writer's file.
bool moveNoReplace(const QString &from,const QString &to,int &error) {
    const auto a=QFile::encodeName(from),b=QFile::encodeName(to);
#ifdef SYS_renameat2
    if (::syscall(SYS_renameat2,AT_FDCWD,a.constData(),AT_FDCWD,b.constData(),RENAME_NOREPLACE)==0) return true;
    error=errno;
    if (error!=ENOSYS && error!=EINVAL && error!=EOPNOTSUPP && error!=ENOTSUP) return false;
#endif
    // A hard link is also atomic and refused if the target already exists.
    if (::link(a.constData(),b.constData())==0) {
        // Temporary directory cleanup can remove the original link later.
        ::unlink(a.constData());
        return true;
    }
    error=errno;
    return false;
}
QString cleanExtension(const QString &ext) {
    QString value=ext.toLower();
    if(value.startsWith('.')) value.remove(0,1);
    static const QRegularExpression safe(QStringLiteral("^[a-z0-9]{1,12}$"));
    return safe.match(value).hasMatch()?value:QString{};
}
}
ConversionQueue::ConversionQueue(QObject *parent):QObject(parent) {
    process_.setProcessChannelMode(QProcess::SeparateChannels);
    // Each converter and any delegated child (ImageMagick/LibreOffice, etc.)
    // gets a private process group, so cancel does not affect unrelated apps.
    process_.setChildProcessModifier([]{::setsid();});
    connect(&process_,&QProcess::started,this,[this]{
        processGroup_=process_.processId();
        // Cancel can be pressed while QProcess is still starting.
        if(cancelRequested_)requestTermination();
    });
    connect(&process_,&QProcess::readyReadStandardOutput,this,&ConversionQueue::readStdout);
    connect(&process_,&QProcess::readyReadStandardError,this,&ConversionQueue::readStderr);
    connect(&process_,&QProcess::errorOccurred,this,&ConversionQueue::onProcessError);
    connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,&ConversionQueue::completeCommand);
}
ConversionQueue::~ConversionQueue(){
    if(process_.state()!=QProcess::NotRunning){terminateProcess(SIGKILL);process_.waitForFinished(2000);}
}
int ConversionQueue::logicalCount() const{
    return format_.aggregateOutput?(sources_.isEmpty()?0:1):static_cast<int>(sources_.size());
}
void ConversionQueue::start(const QStringList &sources,const Format &format,const Options &options,const QString &destinationDirectory){
    if(running_) return;
    sources_=sources; format_=format; options_=options; dest_=destinationDirectory;
    index_=succeeded_=failed_=cancelled_=0;cancelRequested_=active_=false;running_=true;
    Q_EMIT progress(0,logicalCount());
    QTimer::singleShot(0,this,&ConversionQueue::next);
}
void ConversionQueue::cancel(){
    if(!running_||cancelRequested_)return;
    cancelRequested_=true;
    if(process_.state()!=QProcess::NotRunning)requestTermination();
}
void ConversionQueue::requestTermination(){
    const auto pid=process_.processId();
    terminateProcess(SIGTERM);
    QTimer::singleShot(1500,this,[this,pid]{
        if(cancelRequested_ && process_.state()!=QProcess::NotRunning && process_.processId()==pid)
            terminateProcess(SIGKILL);
    });
}
void ConversionQueue::terminateProcess(int signal){
    const auto pid=process_.processId();
    if(pid>0 && ::kill(-static_cast<pid_t>(pid),signal)==0) return;
    if(signal==SIGKILL)process_.kill();else process_.terminate();
}
void ConversionQueue::next(){
    if(!running_)return;
    if(cancelRequested_||index_>=logicalCount()){finishAll();return;}
    active_=true;
    const auto source=sources_.at(index_);
    Q_EMIT itemStarted(index_,logicalCount(),source);
    Q_EMIT activeProgress(-1);
    if(format_.singleInput&&sources_.size()!=1){finishItem({},QStringLiteral("Select exactly one input for this tool."));return;}
    QFileInfo info(source);
    if(!info.isFile()||!info.isReadable()){finishItem({},QStringLiteral("Cannot read the input file."));return;}
    currentDest_=QDir(dest_.isEmpty()?info.absolutePath():dest_).absolutePath();
    if(!QFileInfo(currentDest_).isDir()||!QFileInfo(currentDest_).isWritable()){finishItem({},QStringLiteral("Destination folder is not writable."));return;}
    work_=std::make_unique<QTemporaryDir>(QDir(currentDest_).absoluteFilePath(QStringLiteral(".kconvert-XXXXXX")));
    if(!work_->isValid()){finishItem({},QStringLiteral("Cannot create a private temporary directory: ")+work_->errorString());return;}
    if(format_.aggregateOutput){
        QStringList absolute;
        for(const auto &selected:sources_)absolute<<QFileInfo(selected).absoluteFilePath();
        plan_=makeAggregatePlan(absolute,format_,options_,work_->path());
    }else plan_=makePlan(info.absoluteFilePath(),format_,options_,work_->path());
    if(!plan_.error.isEmpty()){finishItem({},plan_.error);return;}
    if(plan_.commands.isEmpty()||plan_.output.isEmpty()||plan_.directoryOutput!=format_.folderOutput){finishItem({},QStringLiteral("Converter did not provide a valid conversion plan."));return;}
    if(plan_.directoryOutput&&options_.targetBytes>0){finishItem({},QStringLiteral("A target size cannot be applied to an all-pages folder."));return;}
    directoryProtocolError_=false;
    for(const auto &warning:plan_.warnings)Q_EMIT logMessage(warning);
    commandIndex_=0;retryCount_=0;
    launch();
}
void ConversionQueue::launch(){
    if(cancelRequested_){finishItem({},QStringLiteral("Cancelled."),true);return;}
    if(commandIndex_>=plan_.commands.size()){
        finishOrRetry();return;
    }
    const auto &command=plan_.commands.at(commandIndex_);
    if(command.program.isEmpty()){finishItem({},QStringLiteral("Converter command is missing."));return;}
    stderrTail_.clear();stdoutTail_.clear();processGroup_=0;
    process_.setWorkingDirectory(command.workingDirectory.isEmpty()?work_->path():command.workingDirectory);
    process_.setProgram(command.program);process_.setArguments(command.arguments);
    process_.start();
}
void ConversionQueue::readStdout(){
    stdoutTail_+=process_.readAllStandardOutput();
    while (true) {
        const qsizetype i=stdoutTail_.indexOf('\n');
        if(i<0)break;
        const QByteArray line=stdoutTail_.left(i).trimmed();
        stdoutTail_.remove(0,i+1);
        if(plan_.directoryOutput&&line.startsWith("page_count=")){
            bool ok=false;const auto count=line.mid(11).toInt(&ok);
            if(!ok||count<1||count>500||(plan_.expectedFiles>0&&plan_.expectedFiles!=count))directoryProtocolError_=true;
            else plan_.expectedFiles=count;
        }else if(plan_.directoryOutput&&line.startsWith("page_progress=")){
            const auto parts=line.mid(14).split('/');
            bool ok1=false,ok2=false;
            const auto current=parts.size()==2?parts[0].toInt(&ok1):0;
            const auto total=parts.size()==2?parts[1].toInt(&ok2):0;
            if(!ok1||!ok2||total<=0||current<0||current>total||plan_.expectedFiles!=total)directoryProtocolError_=true;
            else Q_EMIT activeProgress(std::min(99,current*100/total));
        }
        if(plan_.durationMs>0&&(line.startsWith("out_time_us=")||line.startsWith("out_time_ms="))){
            bool ok=false;const auto microseconds=line.mid(line.indexOf('=')+1).toLongLong(&ok);
            if(ok&&microseconds>=0)Q_EMIT activeProgress(static_cast<int>(std::min(99.0,100.0*microseconds/(1000.0*plan_.durationMs))));
        }
    }
    if(stdoutTail_.size()>16384)stdoutTail_=stdoutTail_.right(16384);
}
void ConversionQueue::readStderr(){
    stderrTail_+=process_.readAllStandardError();
    if(stderrTail_.size()>16384)stderrTail_=stderrTail_.right(16384);
}
void ConversionQueue::completeCommand(int exitCode,QProcess::ExitStatus exitStatus){
    if(!running_||!active_)return;
    readStdout();readStderr();
    if(cancelRequested_){
        // The parent may exit before a delegated child. Kill the old private
        // process group before removing its staging directory.
        if(processGroup_>0)::kill(-static_cast<pid_t>(processGroup_),SIGKILL);
        processGroup_=0;
        finishItem({},QStringLiteral("Cancelled."),true);return;
    }
    if(exitStatus!=QProcess::NormalExit||exitCode!=0){
        // A failed converter launcher may leave a delegated child running.
        // Stop only this job's private process group before removing staging.
        if(processGroup_>0)::kill(-static_cast<pid_t>(processGroup_),SIGKILL);
        processGroup_=0;
        QString error=QStringLiteral("%1 failed (exit code %2).").arg(QFileInfo(plan_.commands.at(commandIndex_).program).fileName()).arg(exitCode);
        if(!stderrTail_.trimmed().isEmpty())error+=QStringLiteral("\n")+QString::fromLocal8Bit(stderrTail_.trimmed());
        finishItem({},error);return;
    }
    processGroup_=0;
    ++commandIndex_;
    QTimer::singleShot(0,this,&ConversionQueue::launch);
}
void ConversionQueue::onProcessError(QProcess::ProcessError error){
    if(!running_||!active_)return;
    if(error==QProcess::FailedToStart) {
        if(cancelRequested_)finishItem({},QStringLiteral("Cancelled."),true);
        else finishItem({},QStringLiteral("Could not start converter: ")+process_.errorString());
    }
}
QString ConversionQueue::validatedFolder(QString &error) const{
    const QFileInfo output(plan_.output);
    const auto root=QFileInfo(work_->path()).canonicalFilePath();
    const auto canonical=output.canonicalFilePath();
    if(directoryProtocolError_||plan_.expectedFiles<1||plan_.expectedFiles>500){
        error=QStringLiteral("The renderer did not report a valid complete page count.");return {};
    }
    if(root.isEmpty()||!output.isDir()||output.isSymLink()||!canonical.startsWith(root+QLatin1Char('/'))){
        error=QStringLiteral("Converter did not create a valid private output folder.");return {};
    }
    const auto extension=cleanExtension(format_.extension);
    const bool pagePdf=extension==QStringLiteral("pdf");
    if(!pagePdf&&extension!=QStringLiteral("png")&&extension!=QStringLiteral("jpg")&&extension!=QStringLiteral("jpeg")){
        error=QStringLiteral("Invalid page output format.");return {};
    }
    const QDir folder(canonical);
    const auto entries=folder.entryInfoList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot,QDir::Name);
    if(entries.size()!=plan_.expectedFiles){error=QStringLiteral("Expected %1 PDF pages, but received %2 entries. No folder was published.").arg(plan_.expectedFiles).arg(entries.size());return {};}
    const QRegularExpression pageName(QStringLiteral("^page-([0-9]+)[.]")+QRegularExpression::escape(extension)+QStringLiteral("$"));
    QSet<int> pageNumbers;
    QList<QPair<QString,QString>> renames;
    const int digits=std::max(3,static_cast<int>(QString::number(plan_.expectedFiles).size()));
    for(const auto &entry:entries){
        if(!entry.isFile()||entry.isSymLink()||entry.size()<12||!entry.canonicalFilePath().startsWith(canonical+QLatin1Char('/'))){
            error=QStringLiteral("A PDF page output is missing, empty or unsafe.");return {};
        }
        const auto match=pageName.match(entry.fileName());
        bool ok=false;const int page=match.hasMatch()?match.captured(1).toInt(&ok):0;
        if(!ok||page<1||page>plan_.expectedFiles||pageNumbers.contains(page)){
            error=QStringLiteral("The output folder contains duplicate or unexpected page names.");return {};
        }
        pageNumbers.insert(page);
        QFile file(entry.absoluteFilePath());
        if(!file.open(QIODevice::ReadOnly)){error=QStringLiteral("Could not verify a generated page file.");return {};}
        if(pagePdf){
            if(file.read(5)!="%PDF-"||!file.seek(std::max<qint64>(0,file.size()-1024))||!file.readAll().contains("%%EOF")){
                error=QStringLiteral("A generated page is not a complete PDF.");return {};
            }
        }else{
            const bool png=extension==QStringLiteral("png");
            const auto signature=png?QByteArray::fromHex("89504e470d0a1a0a"):QByteArray::fromHex("ffd8");
            const auto trailer=png?QByteArray::fromHex("0000000049454e44ae426082"):QByteArray::fromHex("ffd9");
            if(file.read(signature.size())!=signature||!file.seek(file.size()-trailer.size())||file.read(trailer.size())!=trailer){
                error=QStringLiteral("A generated PDF page is not a complete image.");return {};
            }
        }
        const auto normalized=folder.filePath(QStringLiteral("page-%1.%2").arg(page,digits,10,QLatin1Char('0')).arg(extension));
        if(entry.absoluteFilePath()!=normalized)renames.append({entry.absoluteFilePath(),normalized});
    }
    // Every page has been verified before normalizing the private names.
    // These are unique within the folder, so no collision or overwrite is needed.
    for(const auto &rename:renames){
        int e=0;
        if(!moveNoReplace(rename.first,rename.second,e)){error=QStringLiteral("Could not normalize a private page filename: ")+systemError(e);return {};}
    }
    return canonical;
}
QString ConversionQueue::validatedOutput(QString &error) const{
    if(plan_.directoryOutput)return validatedFolder(error);
    const QFileInfo output(plan_.output);
    const auto root=QFileInfo(work_->path()).canonicalFilePath();
    if(root.isEmpty()||!output.isFile()||output.isSymLink()||output.size()<=0||!output.canonicalFilePath().startsWith(root+QLatin1Char('/'))){
        error=QStringLiteral("Converter did not create a valid output file.");return {};
    }
    if(format_.id==QStringLiteral("image:pdf")||format_.backend==QStringLiteral("pdftools")||format_.aggregateOutput){
        QFile pdf(output.absoluteFilePath());
        if(!pdf.open(QIODevice::ReadOnly)||!pdf.read(5).startsWith("%PDF-")||
           !pdf.seek(std::max<qint64>(0,pdf.size()-1024))||!pdf.readAll().contains("%%EOF")){
            error=QStringLiteral("The image converter did not create a complete PDF. No file was published.");return {};
        }
    }
    return output.absoluteFilePath();
}
void ConversionQueue::finishOrRetry(){
    if(cancelRequested_){finishItem({},QStringLiteral("Cancelled."),true);return;}
    QString error;
    const auto result=validatedOutput(error);
    if(result.isEmpty()){finishItem({},error);return;}
    const qint64 bytes=plan_.directoryOutput?0:QFileInfo(result).size();
    if(options_.targetBytes>0&&bytes>options_.targetBytes){
        const auto limitMessage=QStringLiteral("Target size %1 bytes could not be met (last attempt: %2 bytes). No output was published.")
                                .arg(options_.targetBytes).arg(bytes);
        if(!plan_.retry||retryCount_>=10){finishItem({},limitMessage);return;}
        Plan nextPlan;
        try{
            // Copy the callback: assigning a new Plan destroys the old callback.
            auto retry=plan_.retry;
            nextPlan=retry(bytes);
        }catch(const std::exception &exception){
            finishItem({},limitMessage+QStringLiteral("\n")+QString::fromLocal8Bit(exception.what()));return;
        }catch(...){
            finishItem({},limitMessage);return;
        }
        if(!nextPlan.error.isEmpty()){
            finishItem({},limitMessage+QStringLiteral("\n")+nextPlan.error);return;
        }
        if(nextPlan.commands.isEmpty()||nextPlan.output.isEmpty()){
            finishItem({},limitMessage);return;
        }
        // Every unsuccessful attempt remains private and is disposed. A retry
        // must never publish an oversized intermediate or alter the source.
        if(!QFile::remove(result)){finishItem({},QStringLiteral("Could not remove a private oversized attempt."));return;}
        ++retryCount_;
        plan_=std::move(nextPlan);commandIndex_=0;
        Q_EMIT logMessage(QStringLiteral("Attempt %1: reducing output to fit %2 bytes.").arg(retryCount_+1).arg(options_.targetBytes));
        for(const auto &warning:plan_.warnings)Q_EMIT logMessage(warning);
        Q_EMIT activeProgress(-1);
        QTimer::singleShot(0,this,&ConversionQueue::launch);
        return;
    }
    if(plan_.verifyOutput){
        try{error=plan_.verifyOutput(result);}
        catch(const std::exception &exception){error=QStringLiteral("Output verification failed: ")+QString::fromLocal8Bit(exception.what());}
        catch(...){error=QStringLiteral("Output verification failed.");}
        if(!error.isEmpty()){finishItem({},error);return;}
        if(cancelRequested_){finishItem({},QStringLiteral("Cancelled."),true);return;}
    }
    const auto output=publishOutput(error);
    finishItem(output,error);
}
QString ConversionQueue::publishOutput(QString &error){
    const auto result=validatedOutput(error);if(result.isEmpty())return {};
    const QFileInfo output(result);
    // Independent final cap check: no backend can publish a file over the limit,
    // even if its own compression attempts or size estimate were inaccurate.
    if(options_.targetBytes>0&&output.size()>options_.targetBytes){
        error=QStringLiteral("Output exceeded the requested size. No output was published.");return {};
    }
    const auto extension=cleanExtension(format_.extension);
    if(extension.isEmpty()){error=QStringLiteral("Invalid output extension.");return {};}
    QString base=QFileInfo(sources_.at(index_)).completeBaseName();
    if(base.isEmpty()||base==QStringLiteral(".")||base==QStringLiteral(".."))base=QStringLiteral("converted");
    const QDir folder(currentDest_);
    for(int attempt=0;attempt<10000;++attempt){
        QString target;
        if(plan_.directoryOutput){
            const auto suffix=attempt==0?QString{}:QStringLiteral("-%1").arg(attempt+1);
            target=folder.absoluteFilePath(base+QStringLiteral("-pages")+suffix);
        }else if(format_.aggregateOutput){
            const auto suffix=attempt==0?QString{}:QStringLiteral("-%1").arg(attempt+1);
            target=folder.absoluteFilePath(base+QStringLiteral("-merged")+suffix+QLatin1Char('.')+extension);
        }else{
            QString suffix;
            if(attempt==1)suffix=QStringLiteral("-converted");
            else if(attempt>1)suffix=QStringLiteral("-converted-%1").arg(attempt);
            target=folder.absoluteFilePath(base+suffix+QLatin1Char('.')+extension);
        }
        int e=0;
        if(moveNoReplace(output.absoluteFilePath(),target,e)){
            if(plan_.directoryOutput)Q_EMIT logMessage(QStringLiteral("Published %1 complete PDF pages.").arg(plan_.expectedFiles));
            else if(format_.aggregateOutput)Q_EMIT logMessage(QStringLiteral("Published one merged PDF from %1 selected files.").arg(sources_.size()));
            else if(options_.targetBytes>0)Q_EMIT logMessage(QStringLiteral("Output: %1 bytes (limit: %2 bytes).").arg(QFileInfo(target).size()).arg(options_.targetBytes));
            return target;
        }
        if(e==EEXIST)continue;
        error=QStringLiteral("Cannot publish output without overwriting existing files: ")+systemError(e);return {};
    }
    error=QStringLiteral("Could not find an unused output filename.");return {};
}
void ConversionQueue::finishItem(QString output,QString error,bool cancelled){
    if(!active_)return;
    active_=false;
    work_.reset();plan_={};
    if(cancelled)++cancelled_;else if(error.isEmpty())++succeeded_;else ++failed_;
    if(error.isEmpty())Q_EMIT activeProgress(100);
    Q_EMIT itemFinished(index_,logicalCount(),sources_.at(index_),output,error);
    ++index_;
    Q_EMIT progress(index_,logicalCount());
    QTimer::singleShot(0,this,&ConversionQueue::next);
}
void ConversionQueue::finishAll(){
    // Remaining files are never started after cancellation.
    while(index_<logicalCount()){
        const auto source=sources_.at(index_);
        ++cancelled_;
        Q_EMIT itemFinished(index_,logicalCount(),source,{},QStringLiteral("Cancelled before starting."));
        ++index_;
    }
    Q_EMIT progress(index_,logicalCount());
    running_=false;active_=false;work_.reset();
    Q_EMIT finished(succeeded_,failed_,cancelled_);
}
}

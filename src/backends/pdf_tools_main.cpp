// SPDX-License-Identifier: GPL-3.0-or-later
// Private worker for validated PDF page operations and bounded compression.
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTextStream>
#include <algorithm>
#include <stdexcept>
#include <sys/resource.h>
#include <unistd.h>

namespace {
constexpr int maxPages=500,maxSources=100;
constexpr qint64 maxFile=512LL*1024*1024,maxAggregate=1024LL*1024*1024,maxTarget=1000000000000LL;
constexpr qsizetype maxDiagnostics=1024*1024;
constexpr int totalTimeout=10*60*1000;
QElapsedTimer workerClock;
[[noreturn]] void fail(const QString &s){throw std::runtime_error(s.toStdString());}
QString tool(const QString &name){return QStandardPaths::findExecutable(name);}
void protocol(const QString &s){QTextStream(stdout)<<s<<Qt::endl;}
bool lower(int resource,rlim_t wanted){struct rlimit n{};if(::getrlimit(resource,&n)!=0)return false;if(n.rlim_cur==RLIM_INFINITY||n.rlim_cur>wanted){n.rlim_cur=wanted;if(::setrlimit(resource,&n)!=0)return false;}return true;}

QByteArray execute(const QString &program,const QStringList &args,int timeout,bool poppler=false,qint64 fileLimit=maxFile){
    if(program.isEmpty())fail(QStringLiteral("A required PDF converter is not installed."));
    if(workerClock.elapsed()>=totalTimeout)fail(QStringLiteral("PDF operation exceeded the total time limit."));
    QProcess p;auto env=QProcessEnvironment::systemEnvironment();env.insert(QStringLiteral("LC_ALL"),QStringLiteral("C"));p.setProcessEnvironment(env);
    p.setStandardInputFile(QProcess::nullDevice());
    // Remain in the parent's private process group so cancellation also stops
    // Poppler, QPDF and Ghostscript. Limit individual worker resources.
    p.setChildProcessModifier([fileLimit]{if(!lower(RLIMIT_AS,2ULL*1024*1024*1024)||!lower(RLIMIT_FSIZE,static_cast<rlim_t>(fileLimit))||!lower(RLIMIT_CPU,120))::_exit(125);});
    p.start(program,args,QIODevice::ReadOnly);if(!p.waitForStarted(3000))fail(QStringLiteral("Could not start %1.").arg(QFileInfo(program).fileName()));
    QElapsedTimer clock;clock.start();QByteArray out,err;
    for(;;){
        out+=p.readAllStandardOutput();err+=p.readAllStandardError();
        if(out.size()>maxDiagnostics||err.size()>maxDiagnostics||clock.elapsed()>=timeout||workerClock.elapsed()>=totalTimeout){p.kill();p.waitForFinished(2000);fail(QStringLiteral("PDF converter exceeded its time or diagnostics limit."));}
        if(p.state()==QProcess::NotRunning)break;
        p.waitForReadyRead(50);
    }
    const auto diagnostics=err.toLower();
    const bool parse=poppler&&(diagnostics.contains("syntax error")||diagnostics.contains("syntax warning")||diagnostics.contains("command line error")||diagnostics.contains("i/o error")||diagnostics.contains("internal error"));
    if(p.exitStatus()!=QProcess::NormalExit||p.exitCode()!=0||parse)
        fail(QStringLiteral("%1 could not process a valid PDF. The file may be malformed, encrypted, or exceed the safety limits.").arg(QFileInfo(program).fileName()));
    return out;
}

void validFile(const QString &path,bool output=false){
    const QFileInfo f(path);
    if(!f.isAbsolute()||!f.isFile()||!f.isReadable()||f.size()<=0||f.size()>maxFile||(output&&f.isSymLink())||f.suffix().compare(QStringLiteral("pdf"),Qt::CaseInsensitive)!=0)
        fail(QStringLiteral("A readable, nonempty PDF no larger than 512 MiB is required."));
    QFile file(path);if(!file.open(QIODevice::ReadOnly)||!file.read(5).startsWith("%PDF-")||!file.seek(std::max<qint64>(0,file.size()-1024))||!file.readAll().contains("%%EOF"))
        fail(QStringLiteral("Invalid or truncated PDF header/trailer."));
}
int inspect(const QString &path,bool output=false){
    validFile(path,output);
    const QString info=QString::fromUtf8(execute(tool(QStringLiteral("pdfinfo")),{path},15000,true));
    auto pages=QRegularExpression(QStringLiteral(R"(^Pages:\s*(\d+)\s*$)"),QRegularExpression::MultilineOption).globalMatch(info);
    auto crypt=QRegularExpression(QStringLiteral(R"(^Encrypted:\s*(yes|no)\b)"),QRegularExpression::MultilineOption).globalMatch(info);
    if(!pages.hasNext()||!crypt.hasNext())fail(QStringLiteral("Incomplete PDF inspection result."));
    bool ok=false;const int n=pages.next().captured(1).toInt(&ok);const auto encrypted=crypt.next().captured(1);
    if(!ok||n<1||n>maxPages||pages.hasNext()||crypt.hasNext())fail(QStringLiteral("Invalid PDF page count or more than 500 pages."));
    if(encrypted!=QStringLiteral("no"))fail(QStringLiteral("Encrypted or password-protected PDFs are not supported."));
    const auto qpdf=tool(QStringLiteral("qpdf"));
    if(!qpdf.isEmpty())execute(qpdf,{QStringLiteral("--check"),path},60000);
    // pdfinfo alone may succeed on a damaged page stream. Interpret every
    // page with Poppler, without creating any page images or extracting data.
    execute(tool(QStringLiteral("pdftotext")),{QStringLiteral("-nopgbrk"),path,QProcess::nullDevice()},120000,true);
    return n;
}
void exactPages(const QString &path,int expected){if(inspect(path,true)!=expected)fail(QStringLiteral("The PDF output has an unexpected number of pages."));}
void disk(qint64 input){const auto available=QStorageInfo(QDir::currentPath()).bytesAvailable();if(available<0||available<std::min<qint64>(2*input+16*1024*1024,2*maxAggregate))fail(QStringLiteral("Not enough free space for private PDF output."));}
QString root(){return QDir::current().canonicalPath();}
void fresh(const QString &path,bool directory=false){
    const QFileInfo f(path);
    if(!f.isAbsolute()||f.exists()||f.isSymLink()||QFileInfo(f.absolutePath()).canonicalFilePath()!=root()||(!directory&&f.suffix()!=QStringLiteral("pdf")))
        fail(QStringLiteral("Invalid or existing private PDF output path."));
}
void merge(const QStringList &sources,const QString &output){
    fresh(output);if(sources.size()<2||sources.size()>maxSources)fail(QStringLiteral("Select 2–100 PDF files for merging."));
    QSet<QString> seen;qint64 bytes=0;int pages=0;
    for(const auto &source:sources){
        validFile(source);const QFileInfo f(source);const auto key=f.canonicalFilePath();if(key.isEmpty()||seen.contains(key))fail(QStringLiteral("Select each PDF only once."));seen.insert(key);bytes+=f.size();if(bytes>maxAggregate)fail(QStringLiteral("Selected PDFs exceed the 1 GiB aggregate limit."));pages+=inspect(source);if(pages>maxPages)fail(QStringLiteral("Merged PDF exceeds the 500-page safety limit."));
    }
    disk(bytes);const auto qpdf=tool(QStringLiteral("qpdf"));
    if(!qpdf.isEmpty()){
        QStringList args{QStringLiteral("--empty"),QStringLiteral("--pages")};
        for(const auto &source:sources)args<<source<<QStringLiteral("1-z");
        args<<QStringLiteral("--")<<output;execute(qpdf,args,120000);
    }else{QStringList args=sources;args<<output;execute(tool(QStringLiteral("pdfunite")),args,120000,true);}
    exactPages(output,pages);
}
void split(const QString &source,const QString &output){
    fresh(output,true);const int count=inspect(source);disk(QFileInfo(source).size());
    if(!QDir().mkdir(output))fail(QStringLiteral("Could not create private split directory."));
    protocol(QStringLiteral("page_count=%1").arg(count));
    const QDir folder(output);const auto qpdf=tool(QStringLiteral("qpdf"));qint64 total=0;
    // Emit and validate one file at a time. PDF extraction can duplicate
    // shared resources, so a bulk split could exceed the aggregate budget
    // before we have a chance to inspect it. Each child receives the smaller
    // of the remaining aggregate byte budget and the per-file limit.
    for(int i=1;i<=count;++i){
        const auto cap=std::min(maxFile,maxAggregate-total);
        if(cap<=0)fail(QStringLiteral("Split pages exceeded the 1 GiB output limit."));
        const auto target=folder.filePath(QStringLiteral("page-%1.pdf").arg(i,3,10,QLatin1Char('0')));
        if(QFileInfo::exists(target)||QFileInfo(target).isSymLink())fail(QStringLiteral("Unexpected existing split page."));
        const auto page=QString::number(i);
        if(!qpdf.isEmpty())execute(qpdf,{QStringLiteral("--empty"),QStringLiteral("--pages"),source,page,QStringLiteral("--"),target},120000,false,cap);
        else{
            const auto pattern=folder.filePath(QStringLiteral("piece-%d.pdf"));
            const auto temp=folder.filePath(QStringLiteral("piece-%1.pdf").arg(i));
            if(QFileInfo::exists(temp)||QFileInfo(temp).isSymLink())fail(QStringLiteral("Unexpected private split intermediate."));
            execute(tool(QStringLiteral("pdfseparate")),{QStringLiteral("-f"),page,QStringLiteral("-l"),page,source,pattern},120000,true,cap);
            if(!QFileInfo(temp).isFile()||QFileInfo(temp).isSymLink()||!QFile::rename(temp,target))fail(QStringLiteral("Could not stage the split PDF page."));
        }
        exactPages(target,1);total+=QFileInfo(target).size();if(total>maxAggregate)fail(QStringLiteral("Split pages exceeded the 1 GiB output limit."));
        protocol(QStringLiteral("page_progress=%1/%2").arg(i).arg(count));
    }
    if(folder.entryInfoList(QDir::AllEntries|QDir::Hidden|QDir::NoDotAndDotDot).size()!=count)fail(QStringLiteral("Split PDF did not produce the exact page set."));
}
QString validatedRange(const QString &text,int count){
    if(text.isEmpty())return QStringLiteral("1-z");
    if(text.size()>4096||!QRegularExpression(QStringLiteral(R"(\A[1-9][0-9]*(?:-[1-9][0-9]*)?(?:,[1-9][0-9]*(?:-[1-9][0-9]*)?)*\z)")).match(text).hasMatch())fail(QStringLiteral("Invalid page range. Use 1,3-5 or leave blank for all pages."));
    QSet<int> seen;QStringList normalized;
    for(const auto &item:text.split(QLatin1Char(','))){const auto ends=item.split(QLatin1Char('-'));bool aOk=false,bOk=false;const int a=ends.first().toInt(&aOk),b=ends.last().toInt(&bOk);if(!aOk||!bOk||a<1||a>b||b>count)fail(QStringLiteral("Page range exceeds the actual PDF page count or is reversed."));for(int i=a;i<=b;++i){if(seen.contains(i))fail(QStringLiteral("A page is selected more than once."));seen.insert(i);}normalized.append(a==b?QString::number(a):QStringLiteral("%1-%2").arg(a).arg(b));}
    return normalized.join(QLatin1Char(','));
}
QMap<int,int> rotations(const QString &source,int count){
    const auto info=QString::fromUtf8(execute(tool(QStringLiteral("pdfinfo")),{QStringLiteral("-f"),QStringLiteral("1"),QStringLiteral("-l"),QString::number(count),source},15000,true));
    auto fields=QRegularExpression(QStringLiteral(R"(^Page\s+(\d+)\s+rot:\s*(-?\d+)\s*$)"),QRegularExpression::MultilineOption).globalMatch(info);
    QMap<int,int> result;
    while(fields.hasNext()){const auto m=fields.next();bool pageOk=false,rotOk=false;const int page=m.captured(1).toInt(&pageOk),rot=m.captured(2).toInt(&rotOk);if(!pageOk||!rotOk||page<1||page>count||result.contains(page)||rot%90!=0)fail(QStringLiteral("Invalid PDF page rotation metadata."));result.insert(page,((rot%360)+360)%360);}
    if(count==1&&result.isEmpty()){
        auto single=QRegularExpression(QStringLiteral(R"(^Page rot:\s*(-?\d+)\s*$)"),QRegularExpression::MultilineOption).globalMatch(info);
        if(single.hasNext()){bool ok=false;const int rot=single.next().captured(1).toInt(&ok);if(!ok||rot%90!=0||single.hasNext())fail(QStringLiteral("Invalid single-page rotation metadata."));result.insert(1,((rot%360)+360)%360);}
    }
    if(result.size()!=count)fail(QStringLiteral("Could not verify rotation of every PDF page."));
    return result;
}
void rotate(const QString &source,const QString &output,const QString &degrees,const QString &range){
    fresh(output);if(degrees!=QStringLiteral("90")&&degrees!=QStringLiteral("180")&&degrees!=QStringLiteral("270"))fail(QStringLiteral("Only 90, 180 or 270 degree rotation is supported."));
    const int count=inspect(source);disk(QFileInfo(source).size());const auto pages=validatedRange(range,count);const auto before=rotations(source,count);
    execute(tool(QStringLiteral("qpdf")),{source,QStringLiteral("--rotate=+")+degrees+QLatin1Char(':')+pages,output},120000);exactPages(output,count);
    const auto after=rotations(output,count);QSet<int> selected;
    if(range.isEmpty()){for(int i=1;i<=count;++i)selected.insert(i);}else for(const auto &item:pages.split(QLatin1Char(','))){const auto ends=item.split(QLatin1Char('-'));for(int i=ends.first().toInt();i<=ends.last().toInt();++i)selected.insert(i);}
    for(int i=1;i<=count;++i)if(after.value(i)!=(before.value(i)+(selected.contains(i)?degrees.toInt():0))%360)fail(QStringLiteral("The PDF output did not retain the requested page rotations."));
}
bool publishCandidate(const QString &candidate,const QString &output,int pages,qint64 cap){
    const QFileInfo f(candidate);if(!f.isFile()||f.isSymLink()||f.size()<=0)fail(QStringLiteral("PDF compressor did not produce a valid candidate."));
    if(f.size()<=cap){exactPages(candidate,pages);if(!QFile::rename(candidate,output))fail(QStringLiteral("Could not stage compressed PDF."));return true;}
    if(!QFile::remove(candidate))fail(QStringLiteral("Could not clean private oversized PDF candidate."));
    return false;
}
void compress(const QString &source,const QString &output,const QString &capText){
    fresh(output);bool ok=false;const qint64 cap=capText.toLongLong(&ok);if(!ok||cap<1||cap>maxTarget)fail(QStringLiteral("Set a valid positive PDF byte limit."));
    const int pages=inspect(source);const qint64 bytes=QFileInfo(source).size();disk(bytes);
    if(bytes<=cap){if(!QFile::copy(source,output))fail(QStringLiteral("Could not copy the already-small PDF."));exactPages(output,pages);return;}
    const auto qpdf=tool(QStringLiteral("qpdf"));const auto candidate=QDir(root()).filePath(QStringLiteral("candidate.pdf"));fresh(candidate);
    if(!qpdf.isEmpty()){
        try{execute(qpdf,{source,QStringLiteral("--object-streams=generate"),QStringLiteral("--compress-streams=y"),QStringLiteral("--recompress-flate"),QStringLiteral("--compression-level=9"),candidate},120000);if(publishCandidate(candidate,output,pages,cap))return;}catch(const std::exception &){if(QFileInfo::exists(candidate)&&!QFile::remove(candidate))throw;}
    }
    const auto gs=tool(QStringLiteral("gs"));if(gs.isEmpty())fail(QStringLiteral("Install Ghostscript to meet a smaller PDF byte limit."));
    // Fixed bounded policies. Each starts from the original; no generational
    // loss from feeding successive compressed PDFs into the next attempt.
    for(int dpi:{150,100,72,48,36}){
        fresh(candidate);
        const auto profile=dpi>=100?QStringLiteral("/ebook"):QStringLiteral("/screen");
        QStringList args{QStringLiteral("-dSAFER"),QStringLiteral("-dBATCH"),QStringLiteral("-dNOPAUSE"),QStringLiteral("-dQUIET"),QStringLiteral("-dPDFSTOPONERROR"),QStringLiteral("-sDEVICE=pdfwrite"),QStringLiteral("-dCompatibilityLevel=1.6"),QStringLiteral("-dPDFSETTINGS=")+profile,QStringLiteral("-dDetectDuplicateImages=true"),QStringLiteral("-dDownsampleColorImages=true"),QStringLiteral("-dDownsampleGrayImages=true"),QStringLiteral("-dDownsampleMonoImages=true"),QStringLiteral("-dColorImageResolution=%1").arg(dpi),QStringLiteral("-dGrayImageResolution=%1").arg(dpi),QStringLiteral("-dMonoImageResolution=%1").arg(std::max(72,dpi*2)),QStringLiteral("-dColorImageDownsampleThreshold=1.0"),QStringLiteral("-dGrayImageDownsampleThreshold=1.0"),QStringLiteral("-dMonoImageDownsampleThreshold=1.0"),QStringLiteral("-sOutputFile=")+candidate,QStringLiteral("-f"),source};
        execute(gs,args,120000);if(publishCandidate(candidate,output,pages,cap))return;
    }
    fail(QStringLiteral("The PDF cannot fit the requested byte limit within the bounded compression attempts. Choose a larger maximum. No output was published."));
}
}
int main(int argc,char **argv){
    const QCoreApplication app(argc,argv);workerClock.start();
    try{const auto a=app.arguments();if(a.size()<2)fail(QStringLiteral("Invalid PDF tools arguments."));const auto mode=a.at(1);
        if(mode==QStringLiteral("merge")&&a.size()>=5)merge(a.mid(3),a.at(2));
        else if(mode==QStringLiteral("split")&&a.size()==4)split(a.at(2),a.at(3));
        else if(mode==QStringLiteral("rotate")&&a.size()==6)rotate(a.at(2),a.at(3),a.at(4),a.at(5));
        else if(mode==QStringLiteral("compress")&&a.size()==5)compress(a.at(2),a.at(3),a.at(4));
        else fail(QStringLiteral("Invalid PDF tools arguments."));
        return 0;
    }catch(const std::exception &e){QTextStream(stderr)<<QString::fromUtf8(e.what())<<Qt::endl;return 1;}
}

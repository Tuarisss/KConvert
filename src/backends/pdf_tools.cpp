// SPDX-License-Identifier: GPL-3.0-or-later
#include "backends/pdf_tools.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <algorithm>
namespace kconvert {
namespace {
const QString idPrefix=QStringLiteral("pdftools:");
constexpr int maxFiles=100;
constexpr qint64 maxInput=512LL*1024*1024, maxAggregate=1024LL*1024*1024;
QString worker() {
    const auto path=QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("kconvert-pdf-tools"));
    if(QFileInfo(path).isFile()&&QFileInfo(path).isExecutable())return path;
    return QStandardPaths::findExecutable(QStringLiteral("kconvert-pdf-tools"));
}
bool tool(const QString &name){return !QStandardPaths::findExecutable(name).isEmpty();}
bool pdf(const QString &source){return QFileInfo(source).suffix().compare(QStringLiteral("pdf"),Qt::CaseInsensitive)==0;}
QString validationReason(){
    if(worker().isEmpty())return QStringLiteral("The KConvert PDF tools worker is missing. Reinstall KConvert.");
    if(!tool(QStringLiteral("pdfinfo"))||!tool(QStringLiteral("pdftotext")))return QStringLiteral("Install Poppler utilities (pdfinfo and pdftotext) for PDF validation.");
    return {};
}
Format fmt(const QString &id,const QString &label,const QString &reason){
    Format f; f.id=idPrefix+id; f.label=label; f.extension=QStringLiteral("pdf"); f.backend=QStringLiteral("pdftools"); f.available=reason.isEmpty(); f.unavailableReason=reason; return f;
}
Plan fail(const QString &s){Plan p;p.error=s;return p;}
bool validSource(const QString &source){const QFileInfo f(source);return pdf(source)&&f.isAbsolute()&&f.isFile()&&f.isReadable()&&f.size()>0&&f.size()<=maxInput;}
bool validWork(const QString &work){const QFileInfo f(work);return f.isAbsolute()&&f.isDir()&&!f.isSymLink();}
bool optionsValid(const Options &o){return o.width==0&&o.height==0&&o.bitrateKbps==0&&o.codec.isEmpty()&&!o.hardwareAcceleration&&!o.allowDownscale&&o.speedPreset==QStringLiteral("balanced")&&o.quality>=1&&o.quality<=100;}
QString structuralWarning(){return QStringLiteral("Page contents are not rasterized. Bookmarks, links, forms, metadata, attachments and digital signatures may not be retained.");}
}
QList<Format> pdfToolFormats(const QString &source,const QString &targetId){
    if(!pdf(source))return {};
    QList<Format> result;
    const auto selected=[&](const QString &id){return targetId.isEmpty()||targetId==idPrefix+id;};
    const auto why=validationReason();
    if(selected(QStringLiteral("split"))){auto f=fmt(QStringLiteral("split"),QStringLiteral("Split PDF into individual pages"),why.isEmpty()&&!tool(QStringLiteral("qpdf"))&&!tool(QStringLiteral("pdfseparate"))?QStringLiteral("Install qpdf or Poppler pdfseparate to split PDFs."):why);f.folderOutput=true;f.singleInput=true;result.append(f);}
    for(int degrees : {90,180,270}){
        const auto id=QStringLiteral("rotate%1").arg(degrees);
        if(!selected(id))continue;
        auto f=fmt(id,QStringLiteral("Rotate PDF pages %1° clockwise").arg(degrees),why.isEmpty()&&!tool(QStringLiteral("qpdf"))?QStringLiteral("Install qpdf for lossless PDF page rotation."):why);f.pageSelection=true;result.append(f);
    }
    if(selected(QStringLiteral("compress"))){auto f=fmt(QStringLiteral("compress"),QStringLiteral("Compress PDF to a maximum file size"),why.isEmpty()&&!tool(QStringLiteral("gs"))?QStringLiteral("Install Ghostscript to compress PDFs."):why);f.sizeTarget=true;result.append(f);}
    return result;
}
Plan pdfToolPlan(const QString &source,const Format &requested,const Options &o,const QString &workDir){
    const auto choices=pdfToolFormats(source,requested.id);
    if(choices.size()!=1)return fail(QStringLiteral("Unsupported PDF tool."));
    const auto &f=choices.front();
    if(!f.available)return fail(f.unavailableReason);
    if(!validSource(source)||!validWork(workDir))return fail(QStringLiteral("A readable PDF up to 512 MiB and a private working directory are required."));
    if(!optionsValid(o)||o.targetBytes<0||o.targetBytes>MaxTargetBytes||(!f.sizeTarget&&o.targetBytes!=0)||(!f.pageSelection&&!o.pageRange.isEmpty()))return fail(QStringLiteral("Unsupported PDF tool options."));
    Plan p; const QDir work(workDir); QStringList args;
    if(f.id==idPrefix+QStringLiteral("split")){
        p.output=work.filePath(QStringLiteral("pages")); p.directoryOutput=true; p.expectedFiles=0;
        args={QStringLiteral("split"),source,p.output}; p.warnings={structuralWarning(),QStringLiteral("One PDF is exported per page into a new folder. Encrypted, malformed and oversized PDFs are rejected.")};
    }else if(f.pageSelection){
        if(o.pageRange.size()>4096||(!o.pageRange.isEmpty()&&!QRegularExpression(QStringLiteral(R"(\A[1-9][0-9]*(?:-[1-9][0-9]*)?(?:,[1-9][0-9]*(?:-[1-9][0-9]*)?)*\z)")).match(o.pageRange).hasMatch()))return fail(QStringLiteral("Use a page range such as 1,3-5 or leave it empty for all pages."));
        p.output=work.filePath(QStringLiteral("rotated.pdf"));
        args={QStringLiteral("rotate"),source,p.output,f.id.mid((idPrefix+QStringLiteral("rotate")).size()),o.pageRange};p.warnings={structuralWarning(),QStringLiteral("Rotation is relative to each selected page's current orientation. Empty page range rotates every page.")};
    }else{
        if(o.targetBytes<=0)return fail(QStringLiteral("Set a positive maximum file size for PDF compression."));
        p.output=work.filePath(QStringLiteral("compressed.pdf"));args={QStringLiteral("compress"),source,p.output,QString::number(o.targetBytes)};
        p.warnings={QStringLiteral("An already-small PDF is copied, otherwise lossless qpdf optimization is attempted when available before Ghostscript compression. Ghostscript may reduce image resolution/quality and alter interactive features, metadata, and signatures. No file is published if the requested limit cannot be met.")};
    }
    if(QFileInfo::exists(p.output)||QFileInfo(p.output).isSymLink())return fail(QStringLiteral("The private PDF output already exists."));
    p.commands.append({worker(),args,workDir}); return p;
}
QList<Format> pdfAggregateFormats(const QStringList &sources,const QString &targetId){
    if(!targetId.isEmpty()&&targetId!=idPrefix+QStringLiteral("merge"))return {};
    if(sources.size()<2||sources.size()>maxFiles||std::any_of(sources.cbegin(),sources.cend(),[](const QString &s){return !pdf(s);}))return {};
    auto why=validationReason(); if(why.isEmpty()&&!tool(QStringLiteral("qpdf"))&&!tool(QStringLiteral("pdfunite")))why=QStringLiteral("Install qpdf or Poppler pdfunite to merge PDFs.");
    auto f=fmt(QStringLiteral("merge"),QStringLiteral("Merge PDFs (ordered selection)"),why);f.aggregateOutput=true;return {f};
}
Plan pdfAggregatePlan(const QStringList &sources,const Format &requested,const Options &o,const QString &workDir){
    const auto choices=pdfAggregateFormats(sources,requested.id);
    if(choices.size()!=1)return fail(QStringLiteral("Select 2–100 PDF files to merge in the chosen order."));
    if(!choices.front().available)return fail(choices.front().unavailableReason);
    if(!validWork(workDir)||!optionsValid(o)||o.targetBytes!=0||!o.pageRange.isEmpty())return fail(QStringLiteral("Unsupported merge options or invalid private working directory."));
    qint64 total=0; QSet<QString> seen;
    for(const auto &source:sources){
        const auto info=QFileInfo(source);const auto canonical=info.canonicalFilePath();
        if(!validSource(source)||canonical.isEmpty()||seen.contains(canonical))return fail(QStringLiteral("Each selected PDF must be readable, unique and no larger than 512 MiB."));
        seen.insert(canonical); total+=info.size(); if(total>maxAggregate)return fail(QStringLiteral("The selected PDFs exceed the 1 GiB aggregate input limit."));
    }
    Plan p;p.output=QDir(workDir).filePath(QStringLiteral("merged.pdf"));
    if(QFileInfo::exists(p.output)||QFileInfo(p.output).isSymLink())return fail(QStringLiteral("The private merged PDF already exists."));
    QStringList args{QStringLiteral("merge"),p.output};args+=sources;p.commands.append({worker(),args,workDir});p.warnings={structuralWarning(),QStringLiteral("All pages are merged in the selected file order. Encrypted, malformed and oversized PDFs are rejected.")};return p;
}
}

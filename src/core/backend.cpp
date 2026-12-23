#include "core/backend.h"
#include "backends/image.h"
#include "backends/media.h"
#include "backends/docmesh.h"
#include "backends/pdf_tools.h"
#include <QFileInfo>
#include <QSet>
#include <algorithm>
namespace kconvert {
QList<Format> formatsFor(const QString &source,const QString &targetId) {
    if (!QFileInfo(source).isFile()) return {};
    QList<Format> result;
    if(targetId.isEmpty()||targetId.startsWith(QStringLiteral("image:")))result += imageFormats(source,targetId);
    if(targetId.isEmpty()||targetId.startsWith(QStringLiteral("media:")))result += mediaFormats(source,targetId);
    if(targetId.isEmpty()||targetId.startsWith(QStringLiteral("docmesh:")))result += docmeshFormats(source,targetId);
    if(targetId.isEmpty()||targetId.startsWith(QStringLiteral("pdftools:")))result += pdfToolFormats(source,targetId);
    return result;
}
QList<Format> commonFormats(const QStringList &sources,const QString &targetId) {
    if (sources.isEmpty()) return {};
    auto result = formatsFor(sources.first(),targetId);
    if(sources.size()>1)result.removeIf([](const Format &f){return f.singleInput;});
    for (qsizetype i=1; i<sources.size(); ++i) {
        const auto next = formatsFor(sources.at(i),targetId);
        for (auto it=result.begin(); it!=result.end();) {
            const auto match = std::find_if(next.cbegin(), next.cend(), [&](const Format &f){return f.id==it->id;});
            if (match==next.cend()||match->singleInput||match->extension!=it->extension) { it=result.erase(it); continue; }
            if (!match->available) {
                it->available=false;
                if (it->unavailableReason.isEmpty()) it->unavailableReason=match->unavailableReason;
            }
            it->quality &= match->quality; it->resize &= match->resize; it->metadata &= match->metadata;
            it->bitrate &= match->bitrate; it->codec &= match->codec; it->acceleration &= match->acceleration;
            it->sizeTarget &= match->sizeTarget; it->sizeTargetDownscale &= match->sizeTargetDownscale; it->speedControl &= match->speedControl;
            it->folderOutput &= match->folderOutput;
            it->pageSelection &= match->pageSelection;
            it->trimControl &= match->trimControl; it->streamCopyControl &= match->streamCopyControl;
            const auto otherCodecs=QSet<QString>(match->codecs.cbegin(), match->codecs.cend());
            it->codecs.removeIf([&](const QString &c){return !otherCodecs.contains(c);});
            if (it->codecs.isEmpty()) it->codec=false;
            ++it;
        }
    }
    // Aggregate choices are not a per-file intersection: their semantics are
    // only valid for an explicit, compatible ordered multi-selection.
    if(targetId.isEmpty()||targetId==QStringLiteral("image:pdf-merge"))
        result += imageAggregateFormats(sources,targetId);
    if(targetId.isEmpty()||targetId==QStringLiteral("pdftools:merge"))
        result += pdfAggregateFormats(sources,targetId);
    return result;
}
QString normalizedPresetId(const QString &presetId,const QList<Format> &formats) {
    auto key=presetId.trimmed().toLower();
    if(key==QStringLiteral("jpg"))key=QStringLiteral("jpeg");
    if(key.endsWith(QStringLiteral(":jpg")))key.chop(3),key+=QStringLiteral("jpeg");
    for(const auto &f:formats)if(f.id.toLower()==key)return f.id;
    for(const auto &f:formats){
        if(f.id.section(':',-1).toLower()==key)return f.id;
        // A filename extension is not consent to split, rotate, merge, trim,
        // remove streams or remux. Those operations require an explicit ID.
        if(f.aggregateOutput||f.backend==QStringLiteral("pdftools")||f.id==QStringLiteral("media:trim")||
           f.id==QStringLiteral("media:remove-audio")||f.id.startsWith(QStringLiteral("media:remux-")))continue;
        auto ext=f.extension.toLower();if(ext.startsWith('.'))ext.remove(0,1);
        if(ext==QStringLiteral("jpg"))ext=QStringLiteral("jpeg");
        if(ext==key)return f.id;
    }
    return {};
}
Plan makePlan(const QString &source,const Format &format,const Options &options,const QString &workDir) {
    if(format.aggregateOutput)return {{},{},QStringLiteral("This format requires an ordered multi-file selection.")};
    if (!QFileInfo(source).isFile()) return {{},{},QStringLiteral("Input is not a regular file.")};
    const auto choices=formatsFor(source,options.hardwareAcceleration?QString{}:format.id);
    auto match=std::find_if(choices.cbegin(),choices.cend(),[&](const Format &f){return f.id==format.id;});
    if (match==choices.cend()) return {{},{},QStringLiteral("This input cannot be converted to the chosen format.")};
    if (!match->available) return {{},{},match->unavailableReason.isEmpty()?QStringLiteral("Required converter is not available."):match->unavailableReason};
    if (options.quality < 1 || options.quality > 100 || options.width < 0 || options.height < 0 || options.width > 32768 || options.height > 32768 || options.bitrateKbps < 0 || options.bitrateKbps > 2000000)
        return {{},{},QStringLiteral("Invalid conversion options.")};
    if (!options.codec.isEmpty() && !match->codecs.contains(options.codec)) return {{},{},QStringLiteral("Unsupported codec for this format.")};
    if (options.hardwareAcceleration && !match->acceleration) return {{},{},QStringLiteral("Hardware acceleration is unavailable.")};
    if(options.targetBytes<0||options.targetBytes>MaxTargetBytes)return {{},{},QStringLiteral("Target size must be from 1 byte to 1 TB, or zero to disable.")};
    if(options.targetBytes>0&&(!match->sizeTarget||match->folderOutput))return {{},{},QStringLiteral("A strict target file size is not supported for this format.")};
    if(options.allowDownscale&&(!options.targetBytes||!match->sizeTargetDownscale))return {{},{},QStringLiteral("Automatic downscaling is not supported for this conversion.")};
    if(options.speedPreset!=QStringLiteral("balanced")&&options.speedPreset!=QStringLiteral("fast")&&options.speedPreset!=QStringLiteral("quality"))
        return {{},{},QStringLiteral("Unknown speed preset.")};
    if(options.speedPreset!=QStringLiteral("balanced")&&!match->speedControl)return {{},{},QStringLiteral("A speed preset is not supported for this format.")};
    if(!options.pageRange.isEmpty()&&!match->pageSelection)return {{},{},QStringLiteral("Choose a PDF page-selection action to use a page range.")};
    if((options.trimStartMs!=0||options.trimEndMs!=-1)&&!match->trimControl)return {{},{},QStringLiteral("Trim times require a media trim action.")};
    if(options.streamCopy&&!match->streamCopyControl)return {{},{},QStringLiteral("Stream-copy trim is unavailable for this format.")};
    if(options.trimStartMs<0||options.trimEndMs< -1||(options.trimEndMs!=-1&&options.trimEndMs<=options.trimStartMs))return {{},{},QStringLiteral("Invalid start or end time.")};
    if (match->backend==QStringLiteral("image")) return imagePlan(source,*match,options,workDir);
    if (match->backend==QStringLiteral("media")) return mediaPlan(source,*match,options,workDir);
    if (match->backend==QStringLiteral("docmesh")) return docmeshPlan(source,*match,options,workDir);
    if (match->backend==QStringLiteral("pdftools")) return pdfToolPlan(source,*match,options,workDir);
    return {{},{},QStringLiteral("Conversion backend not found.")};
}
Plan makeAggregatePlan(const QStringList &sources,const Format &format,const Options &options,const QString &workDir){
    const auto fail=[](const QString &message){Plan p;p.error=message;return p;};
    const bool images=format.id==QStringLiteral("image:pdf-merge");
    const bool documents=format.id==QStringLiteral("pdftools:merge");
    if(!format.aggregateOutput||(!images&&!documents))return fail(QStringLiteral("Unsupported aggregate conversion."));
    if(sources.size()<2)return fail(images?QStringLiteral("Select at least two images to merge into one PDF."):QStringLiteral("Select at least two PDFs to merge."));
    QSet<QString> seen;
    for(const auto &source:sources){
        const QFileInfo info(source);
        if(!info.isFile()||!info.isReadable()||!info.isAbsolute())return fail(QStringLiteral("Cannot read one of the selected files."));
        const auto key=info.canonicalFilePath();
        if(key.isEmpty()||seen.contains(key))return fail(QStringLiteral("Select each file only once for a merged PDF."));
        seen.insert(key);
    }
    const auto choices=images?imageAggregateFormats(sources,format.id):pdfAggregateFormats(sources,format.id);
    const auto match=std::find_if(choices.cbegin(),choices.cend(),[&](const Format &f){return f.id==format.id;});
    if(match==choices.cend()||!match->aggregateOutput||match->folderOutput)
        return fail(images?QStringLiteral("Every selected file must be a supported image."):QStringLiteral("Every selected file must be a supported PDF."));
    if(!match->available)return fail(match->unavailableReason.isEmpty()?QStringLiteral("The PDF merge converter is unavailable."):match->unavailableReason);
    if(options.targetBytes!=0||options.allowDownscale||options.width!=0||options.height!=0||
       options.bitrateKbps!=0||!options.codec.isEmpty()||options.hardwareAcceleration||
       options.speedPreset!=QStringLiteral("balanced")||options.quality<1||options.quality>100||
       !options.pageRange.isEmpty()||options.trimStartMs!=0||options.trimEndMs!=-1||options.streamCopy)
        return fail(QStringLiteral("Target size, resize, codec and custom encoder settings are not supported for merged PDFs."));
    return images?imageAggregatePlan(sources,*match,options,workDir):pdfAggregatePlan(sources,*match,options,workDir);
}

}

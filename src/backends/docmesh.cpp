#include "backends/docmesh.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace kconvert {
namespace {

const QString backendId = QStringLiteral("docmesh");

QString suffixOf(const QString &source)
{
    return QFileInfo(source).suffix().toLower();
}

QString officeFamily(const QString &extension)
{
    static const QStringList writer = {
        QStringLiteral("doc"), QStringLiteral("docx"), QStringLiteral("odt"),
        QStringLiteral("rtf"), QStringLiteral("txt"), QStringLiteral("ott")
    };
    static const QStringList calc = {
        QStringLiteral("xls"), QStringLiteral("xlsx"), QStringLiteral("ods"),
        QStringLiteral("ots"), QStringLiteral("csv")
    };
    static const QStringList impress = {
        QStringLiteral("ppt"), QStringLiteral("pptx"), QStringLiteral("odp"),
        QStringLiteral("otp")
    };
    if (writer.contains(extension))
        return QStringLiteral("writer");
    if (calc.contains(extension))
        return QStringLiteral("calc");
    if (impress.contains(extension))
        return QStringLiteral("impress");
    if (extension == QStringLiteral("odg"))
        return QStringLiteral("draw");
    return {};
}

const QStringList meshTypes = {
    QStringLiteral("stl"), QStringLiteral("obj"),
    QStringLiteral("ply"), QStringLiteral("3mf")
};

QString officeExecutable()
{
    auto path = QStandardPaths::findExecutable(QStringLiteral("libreoffice"));
    if (path.isEmpty())
        path = QStandardPaths::findExecutable(QStringLiteral("soffice"));
    return path;
}

QString pdfTextExecutable()
{
    const QString adjacent = QDir(QCoreApplication::applicationDirPath())
                                 .filePath(QStringLiteral("kconvert-pdf-text"));
    if (QFileInfo(adjacent).isExecutable() && QFileInfo(adjacent).isFile())
        return adjacent;
    return QStandardPaths::findExecutable(QStringLiteral("kconvert-pdf-text"));
}

QString officeUnavailable()
{
    if (officeExecutable().isEmpty())
        return QStringLiteral("Install LibreOffice with Writer, Calc or Impress as appropriate for office conversions.");
    if (pdfTextExecutable().isEmpty())
        return QStringLiteral("The KConvert document worker is missing. Reinstall KConvert.");
    return {};
}

QString pdfPagesExecutable()
{
    const QString adjacent = QDir(QCoreApplication::applicationDirPath())
                                 .filePath(QStringLiteral("kconvert-pdf-pages"));
    if (QFileInfo(adjacent).isExecutable() && QFileInfo(adjacent).isFile())
        return adjacent;
    return QStandardPaths::findExecutable(QStringLiteral("kconvert-pdf-pages"));
}

QString mesh3mfExecutable()
{
    // Discover the optional sibling helper in both build/install trees.
    const QString adjacent = QDir(QCoreApplication::applicationDirPath())
                                 .filePath(QStringLiteral("kconvert-mesh3mf"));
    if (QFileInfo(adjacent).isExecutable() && QFileInfo(adjacent).isFile())
        return adjacent;
    return QStandardPaths::findExecutable(QStringLiteral("kconvert-mesh3mf"));
}

QString meshUnavailable(const QString &from, const QString &to,
                        bool helperAvailable, bool blenderAvailable)
{
    const bool uses3mf = from == QStringLiteral("3mf") || to == QStringLiteral("3mf");
    if (uses3mf && !helperAvailable)
        return QStringLiteral("3MF support requires the optional lib3mf helper. "
                              "Rebuild KConvert with the lib3mf development package.");
    const bool direct3mf =
        (from == QStringLiteral("3mf") && to == QStringLiteral("stl")) ||
        (from == QStringLiteral("stl") && to == QStringLiteral("3mf"));
    if (!direct3mf && !blenderAvailable)
        return QStringLiteral("Install Blender for STL, OBJ and PLY mesh conversion.");
    return {};
}

Format format(const QString &id, const QString &label, const QString &extension,
              const QString &unavailable = {})
{
    Format result;
    result.id = backendId + QLatin1Char(':') + id;
    result.label = label;
    result.extension = extension;
    result.backend = backendId;
    result.available = unavailable.isEmpty();
    result.unavailableReason = unavailable;
    return result;
}

Plan failure(const QString &why)
{
    Plan plan;
    plan.error = why;
    return plan;
}

bool secureOfficeProfile(const QString &profile)
{
    // A fresh user profile per job prevents interaction with an already-running
    // LibreOffice instance. Explicitly disable macros outside trusted locations;
    // this profile has no user-added trusted locations.
    const QString userDirectory = QDir(profile).filePath(QStringLiteral("user"));
    if (QFileInfo::exists(profile) || QFileInfo(profile).isSymLink() ||
        !QDir().mkpath(userDirectory))
        return false;
    QSaveFile config(QDir(userDirectory).filePath(QStringLiteral("registrymodifications.xcu")));
    if (!config.open(QIODevice::WriteOnly))
        return false;
    const QByteArray xml = R"(<?xml version="1.0" encoding="UTF-8"?>
<oor:items xmlns:oor="http://openoffice.org/2001/registry">
  <item oor:path="/org.openoffice.Office.Common/Security/Scripting">
    <prop oor:name="MacroSecurityLevel" oor:op="fuse"><value>3</value></prop>
    <prop oor:name="DisableMacrosExecution" oor:op="fuse"><value>true</value></prop>
    <prop oor:name="BlockUntrustedRefererLinks" oor:op="fuse"><value>true</value></prop>
    <prop oor:name="DisableActiveContent" oor:op="fuse"><value>true</value></prop>
    <prop oor:name="DisableOLEAutomation" oor:op="fuse"><value>true</value></prop>
  </item>
  <item oor:path="/org.openoffice.Office.Writer/Content/Update">
    <prop oor:name="Link" oor:op="fuse"><value>2</value></prop>
  </item>
  <item oor:path="/org.openoffice.Office.Calc/Content/Update">
    <prop oor:name="Link" oor:op="fuse"><value>1</value></prop>
  </item>
</oor:items>
)";
    if (config.write(xml) != xml.size())
        return false;
    return config.commit();
}

const char *blenderScript = R"PY(
import bpy
import os
import sys

source, target, from_type, to_type = sys.argv[sys.argv.index("--") + 1:]
bpy.ops.object.select_all(action="SELECT")
bpy.ops.object.delete(use_global=False)

# Keep the raw coordinate system (Y-forward, Z-up) and unitless geometry.
# Blender's older import/export add-ons are available on some LTS systems;
# newer versions provide native wm operators instead.
def has_op(group, name):
    return name in dir(group)

def finished(result):
    if "FINISHED" not in result:
        raise RuntimeError("Blender did not finish the mesh operation")

if from_type == "obj":
    if has_op(bpy.ops.wm, "obj_import"):
        finished(bpy.ops.wm.obj_import(filepath=source, forward_axis="Y", up_axis="Z"))
    elif has_op(bpy.ops.import_scene, "obj"):
        finished(bpy.ops.import_scene.obj(filepath=source, axis_forward="Y", axis_up="Z"))
    else:
        raise RuntimeError("OBJ importer is unavailable")
elif from_type == "ply":
    if has_op(bpy.ops.wm, "ply_import"):
        finished(bpy.ops.wm.ply_import(filepath=source, forward_axis="Y", up_axis="Z", global_scale=1.0))
    elif has_op(bpy.ops.import_mesh, "ply"):
        finished(bpy.ops.import_mesh.ply(filepath=source))
    else:
        raise RuntimeError("PLY importer is unavailable")
elif from_type == "stl":
    if has_op(bpy.ops.wm, "stl_import"):
        finished(bpy.ops.wm.stl_import(filepath=source, forward_axis="Y", up_axis="Z", global_scale=1.0))
    elif has_op(bpy.ops.import_mesh, "stl"):
        finished(bpy.ops.import_mesh.stl(filepath=source, axis_forward="Y", axis_up="Z", global_scale=1.0))
    else:
        raise RuntimeError("STL importer is unavailable")
else:
    raise RuntimeError("Unsupported input mesh format")

meshes = [obj for obj in bpy.context.scene.objects if obj.type == "MESH"]
if not meshes or any(not len(obj.data.polygons) for obj in meshes):
    raise RuntimeError("No polygon geometry or a mixed point cloud; empty meshes are unsupported")
# Don't silently drop non-mesh curves or other geometry.
if any(obj.type not in ("MESH", "EMPTY") for obj in bpy.context.scene.objects):
    raise RuntimeError("Input contains non-polygon geometry")
bpy.ops.object.select_all(action="DESELECT")
for obj in meshes:
    obj.select_set(True)
bpy.context.view_layer.objects.active = meshes[0]

if to_type == "obj":
    if has_op(bpy.ops.wm, "obj_export"):
        finished(bpy.ops.wm.obj_export(filepath=target, forward_axis="Y", up_axis="Z",
                                      export_selected_objects=True, export_materials=False,
                                      export_uv=False, export_normals=True))
    elif has_op(bpy.ops.export_scene, "obj"):
        finished(bpy.ops.export_scene.obj(filepath=target, axis_forward="Y", axis_up="Z",
                                           use_selection=True, use_materials=False, use_uvs=False))
    else:
        raise RuntimeError("OBJ exporter is unavailable")
elif to_type == "stl":
    if has_op(bpy.ops.wm, "stl_export"):
        finished(bpy.ops.wm.stl_export(filepath=target, forward_axis="Y", up_axis="Z",
                                      global_scale=1.0, export_selected_objects=True))
    elif has_op(bpy.ops.export_mesh, "stl"):
        finished(bpy.ops.export_mesh.stl(filepath=target, axis_forward="Y", axis_up="Z",
                                         global_scale=1.0, use_selection=True))
    else:
        raise RuntimeError("STL exporter is unavailable")
elif to_type == "ply":
    # Legacy PLY only exports the active object; combining first preserves
    # every selected mesh and its transforms on old and new Blender.
    if len(meshes) > 1:
        finished(bpy.ops.object.join())
    if has_op(bpy.ops.wm, "ply_export"):
        finished(bpy.ops.wm.ply_export(filepath=target, forward_axis="Y", up_axis="Z",
                                      global_scale=1.0, export_selected_objects=True,
                                      export_uv=False, export_colors="NONE"))
    elif has_op(bpy.ops.export_mesh, "ply"):
        finished(bpy.ops.export_mesh.ply(filepath=target))
    else:
        raise RuntimeError("PLY exporter is unavailable")
else:
    raise RuntimeError("Unsupported output mesh format")

if not os.path.isfile(target) or os.path.getsize(target) == 0:
    raise RuntimeError("No mesh output was created")
)PY";

Command blenderCommand(const QString &source, const QString &target, const QString &from,
                       const QString &to, const QString &workDir)
{
    return { QStandardPaths::findExecutable(QStringLiteral("blender")),
             { QStringLiteral("--background"), QStringLiteral("--factory-startup"),
               QStringLiteral("--disable-autoexec"), QStringLiteral("--python-exit-code"),
               QStringLiteral("70"), QStringLiteral("--python-expr"),
               QString::fromUtf8(blenderScript), QStringLiteral("--"), source, target,
               from, to }, workDir };
}

Command mesh3mfCommand(const QString &source, const QString &target, const QString &workDir)
{
    return { mesh3mfExecutable(), { source, target }, workDir };
}

constexpr int maxPdfJpegAttempts = 6;

Plan pdfPagePlan(const QString &source, bool jpeg, const Options &options,
                 const QString &workDir, int quality, int attempt)
{
    Plan plan;
    const bool bounded = options.targetBytes > 0;
    const QString prefix = QDir(workDir).filePath(bounded
        ? QStringLiteral("pdf-page-attempt-%1").arg(attempt)
        : QStringLiteral("pdf-page"));
    plan.output = prefix + (jpeg ? QStringLiteral(".jpg") : QStringLiteral(".png"));
    if (QFileInfo::exists(plan.output) || QFileInfo(plan.output).isSymLink())
        return failure(QStringLiteral("The output already exists."));

    QStringList args = { QStringLiteral("-f"), QStringLiteral("1"), QStringLiteral("-l"),
                         QStringLiteral("1"), QStringLiteral("-singlefile"),
                         QStringLiteral("-r"), QStringLiteral("150"),
                         jpeg ? QStringLiteral("-jpeg") : QStringLiteral("-png") };
    if (jpeg) {
        auto encoding = QStringLiteral("quality=%1").arg(quality);
        if (bounded)
            encoding += QStringLiteral(",optimize=y");
        args << QStringLiteral("-jpegopt") << encoding;
    }
    if (options.width > 0 || options.height > 0) {
        // Explicit resize retains the caller's requested dimensions. Target
        // size retries change only JPEG quality, never page dimensions.
        args << QStringLiteral("-scale-to-x") << QString::number(options.width > 0 ? std::min(options.width, 20000) : -1)
             << QStringLiteral("-scale-to-y") << QString::number(options.height > 0 ? std::min(options.height, 20000) : -1);
    }
    args << source << prefix;
    plan.commands.append(Command{ QStandardPaths::findExecutable(QStringLiteral("pdftoppm")), args, workDir });
    plan.warnings.append(QStringLiteral("Only the first PDF page is rendered; remaining pages are not included."));

    if (bounded && jpeg) {
        // Retry only after the runner has measured an oversized output. Reduce
        // quality strictly each time and guarantee a quality=1 attempt within
        // the bounded budget. The core runner validates the actual byte count
        // again before publishing any file.
        plan.retry = [source, options, workDir, quality, attempt](qint64 actualBytes) -> Plan {
            if (actualBytes <= options.targetBytes)
                return failure(QStringLiteral("The JPEG already meets the target size."));
            if (quality == 1 || attempt + 1 >= maxPdfJpegAttempts)
                return failure(QStringLiteral("The first PDF page cannot fit the requested byte limit at minimum JPEG quality. Increase the target size or explicitly reduce the page dimensions."));
            const double ratio = static_cast<double>(options.targetBytes) /
                                 static_cast<double>(actualBytes);
            int next = std::clamp(static_cast<int>(std::floor(quality * std::clamp(std::sqrt(ratio), 0.15, 0.94))),
                                  1, quality - 1);
            if (attempt + 2 == maxPdfJpegAttempts)
                next = 1;
            return pdfPagePlan(source, true, options, workDir, next, attempt + 1);
        };
        if (attempt == 0)
            plan.warnings.append(QStringLiteral("Target size applies to the first-page JPEG image only. JPEG quality may be reduced; dimensions stay fixed."));
    }
    return plan;
}

} // namespace

QList<Format> docmeshFormats(const QString &source, const QString &targetId)
{
    const QString from = suffixOf(source);
    const auto selected = [&targetId](const QString &id) {
        return targetId.isEmpty() || targetId == backendId + QLatin1Char(':') + id;
    };
    const QString family = officeFamily(from);
    if (!family.isEmpty()) {
        QList<Format> result;
        QStringList targets{QStringLiteral("pdf")};
        if (family == QStringLiteral("writer"))
            targets << QStringLiteral("docx") << QStringLiteral("odt") << QStringLiteral("txt");
        else if (family == QStringLiteral("calc"))
            targets << QStringLiteral("xlsx") << QStringLiteral("ods") << QStringLiteral("csv");
        else if (family == QStringLiteral("impress"))
            targets << QStringLiteral("pptx") << QStringLiteral("odp");
        const QString why = officeUnavailable();
        for (const auto &to : targets) {
            if (from == to || !selected(to))
                continue;
            const QString title = to == QStringLiteral("txt") ? QStringLiteral("TXT (plain text, UTF-8)")
                : to == QStringLiteral("csv") ? QStringLiteral("CSV (first sheet, UTF-8)")
                : to.toUpper() + QStringLiteral(" document");
            result.append(format(to, title, to, why));
        }
        return result;
    }
    if (from == QStringLiteral("pdf")) {
        const bool allPng = selected(QStringLiteral("pdf-all-png"));
        const bool allJpg = selected(QStringLiteral("pdf-all-jpg"));
        const bool firstPng = selected(QStringLiteral("pdf-png"));
        const bool firstJpg = selected(QStringLiteral("pdf-jpg"));
        const bool text = selected(QStringLiteral("pdf-text"));
        const bool docx = selected(QStringLiteral("pdf-docx"));
        if (!allPng && !allJpg && !firstPng && !firstJpg && !text && !docx)
            return {};
        const QString why = QStandardPaths::findExecutable(QStringLiteral("pdftoppm")).isEmpty()
            ? QStringLiteral("Install Poppler utilities (pdftoppm) to render PDF pages.")
            : QString();
        QList<Format> result;
        if (allPng || allJpg) {
            QString allWhy = why;
            if (allWhy.isEmpty() && QStandardPaths::findExecutable(QStringLiteral("pdfinfo")).isEmpty())
                allWhy = QStringLiteral("Install Poppler utilities (pdfinfo) to inspect all PDF pages.");
            if (allWhy.isEmpty() && pdfPagesExecutable().isEmpty())
                allWhy = QStringLiteral("The KConvert PDF page worker is missing. Reinstall KConvert.");
            auto png = format(QStringLiteral("pdf-all-png"), QStringLiteral("PNG images (all PDF pages)"),
                              QStringLiteral("png"), allWhy);
            auto jpg = format(QStringLiteral("pdf-all-jpg"), QStringLiteral("JPEG images (all PDF pages)"),
                              QStringLiteral("jpg"), allWhy);
            png.resize = true;
            jpg.resize = true;
            jpg.quality = true;
            png.folderOutput = true;
            jpg.folderOutput = true;
            if (allPng)
                result.append(png);
            if (allJpg)
                result.append(jpg);
        }
        auto png = format(QStringLiteral("pdf-png"), QStringLiteral("PNG image (first PDF page)"),
                          QStringLiteral("png"), why);
        auto jpg = format(QStringLiteral("pdf-jpg"), QStringLiteral("JPEG image (first PDF page)"),
                          QStringLiteral("jpg"), why);
        png.resize = true;
        jpg.resize = true;
        jpg.quality = true;
        jpg.sizeTarget = true;
        if (firstPng)
            result.append(png);
        if (firstJpg)
            result.append(jpg);
        if (text || docx) {
            QString textWhy;
            if (QStandardPaths::findExecutable(QStringLiteral("pdftotext")).isEmpty() ||
                QStandardPaths::findExecutable(QStringLiteral("pdfinfo")).isEmpty())
                textWhy = QStringLiteral("Install Poppler utilities (pdftotext and pdfinfo) to extract PDF text.");
            else if (pdfTextExecutable().isEmpty())
                textWhy = QStringLiteral("The KConvert document worker is missing. Reinstall KConvert.");
            if (text)
                result.append(format(QStringLiteral("pdf-text"), QStringLiteral("TXT (extract PDF text, no OCR)"),
                                     QStringLiteral("txt"), textWhy));
            if (docx)
                result.append(format(QStringLiteral("pdf-docx"), QStringLiteral("DOCX (editable PDF text, no layout/OCR)"),
                                     QStringLiteral("docx"), textWhy.isEmpty() ? officeUnavailable() : textWhy));
        }
        return result;
    }
    if (meshTypes.contains(from)) {
        QList<Format> result;
        // Discover each executable at most once per lookup, and do not probe
        // any unrelated tool for a targeted conversion.
        bool needHelper = false;
        bool needBlender = false;
        for (const QString &to : meshTypes) {
            if (from == to || !selected(to))
                continue;
            needHelper |= from == QStringLiteral("3mf") || to == QStringLiteral("3mf");
            needBlender |= !((from == QStringLiteral("3mf") && to == QStringLiteral("stl")) ||
                             (from == QStringLiteral("stl") && to == QStringLiteral("3mf")));
        }
        const bool helperAvailable = !needHelper || !mesh3mfExecutable().isEmpty();
        const bool blenderAvailable = !needBlender ||
            !QStandardPaths::findExecutable(QStringLiteral("blender")).isEmpty();
        for (const QString &to : meshTypes) {
            if (from == to || !selected(to))
                continue;
            const QString title = to.toUpper() + QStringLiteral(" mesh (geometry only)");
            result.append(format(to, title, to, meshUnavailable(from, to, helperAvailable, blenderAvailable)));
        }
        return result;
    }
    return {};
}

Plan docmeshPlan(const QString &source, const Format &requested,
                 const Options &options, const QString &workDir)
{
    const auto choices = docmeshFormats(source, requested.id);
    auto match = std::find_if(choices.cbegin(), choices.cend(), [&requested](const Format &f) {
        return f.id == requested.id;
    });
    if (match == choices.cend())
        return failure(QStringLiteral("Unsupported document or mesh conversion."));
    if (options.targetBytes < 0 || options.targetBytes > MaxTargetBytes)
        return failure(QStringLiteral("Target size must be from 1 byte to 1 TB, or zero to disable."));
    if (options.targetBytes > 0 && !match->sizeTarget)
        return failure(QStringLiteral("Target-size conversion is unsupported for this document or mesh format. No data will be removed automatically."));
    if (options.allowDownscale && (!options.targetBytes || !match->sizeTargetDownscale))
        return failure(QStringLiteral("Automatic downscaling is not supported for this format. Set the page dimensions explicitly."));
    if (!match->available)
        return failure(match->unavailableReason);
    if (!QFileInfo(source).isFile() || !QFileInfo(source).isAbsolute())
        return failure(QStringLiteral("The input file does not exist or is not absolute."));
    if (!QFileInfo(workDir).isDir() || !QFileInfo(workDir).isAbsolute())
        return failure(QStringLiteral("The private working directory is invalid."));

    const QString from = suffixOf(source);
    Plan plan;
    const QDir work(workDir);
    const bool office = !officeFamily(from).isEmpty();
    const bool pdfDocx = match->id == QStringLiteral("docmesh:pdf-docx");
    const bool pdfText = match->id == QStringLiteral("docmesh:pdf-text");
    if (office || pdfDocx || pdfText) {
        const QString profile = work.filePath(QStringLiteral("lo-profile"));
        const QString outDir = work.filePath(QStringLiteral("lo-output"));
        if (QFileInfo::exists(outDir) || QFileInfo(outDir).isSymLink() || !QDir().mkdir(outDir) ||
            ((office || pdfDocx) && !secureOfficeProfile(profile)))
            return failure(QStringLiteral("Could not create fresh private document output and LibreOffice profile."));
        const QString base = office ? QFileInfo(source).completeBaseName() : QStringLiteral("extracted");
        plan.output = QDir(outDir).filePath(base + QLatin1Char('.') + match->extension);
        const QString mode = office ? QStringLiteral("office") : pdfDocx ? QStringLiteral("pdf-docx") : QStringLiteral("pdf-text");
        plan.commands.append(Command{pdfTextExecutable(), {mode, source, plan.output, profile}, workDir});
        if (pdfDocx || pdfText)
            plan.warnings.append(QStringLiteral("Extracted existing PDF text only; no OCR, images, original page layout or guaranteed reading order. Scanned and textless PDFs are rejected."));
        if (office)
            plan.warnings.append(QStringLiteral("Document rendering and formatting may differ from the original application."));
        if (from == QStringLiteral("csv"))
            plan.warnings.append(QStringLiteral("CSV input is UTF-8 comma-delimited with double-quote fields. Formula expressions are imported as text, and numeric types may be inferred."));
        if (match->extension == QStringLiteral("csv"))
            plan.warnings.append(QStringLiteral("CSV exports only the first sheet as UTF-8 comma-delimited values. Other sheets, formulas, charts and formatting are not preserved. Import formula-like text as text when reopening CSV in spreadsheet software."));
        if (office && match->extension == QStringLiteral("txt"))
            plan.warnings.append(QStringLiteral("Plain UTF-8 text does not retain formatting, images or other document objects."));
    } else if (from == QStringLiteral("pdf")) {
        if (match->folderOutput) {
            if (options.width < 0 || options.height < 0 || options.width > 8192 || options.height > 8192)
                return failure(QStringLiteral("All-page PDF export requires dimensions between 0 and 8192 pixels."));
            plan.output = work.filePath(QStringLiteral("pages"));
            const QFileInfo target(plan.output);
            if (target.exists() || target.isSymLink())
                return failure(QStringLiteral("The private page output directory already exists."));
            plan.directoryOutput = true;
            // The helper reports the exact count after bounded pdfinfo
            // preflight; the queue independently verifies that entire set.
            plan.expectedFiles = 0;
            plan.commands.append(Command{
                pdfPagesExecutable(), { source, plan.output, match->extension,
                    QString::number(std::clamp(options.quality, 1, 100)),
                    QString::number(options.width), QString::number(options.height) }, workDir });
            plan.warnings.append(QStringLiteral("Every PDF page is rendered into a separate image in one new folder. Encrypted, oversized and malformed PDF files are rejected instead of exporting incomplete page sets."));
            return plan;
        }
        return pdfPagePlan(source, match->extension == QStringLiteral("jpg"), options,
                           workDir, std::clamp(options.quality, 1, 100), 0);
    } else {
        const QString to = match->extension;
        plan.output = work.filePath(QStringLiteral("converted.") + to);
        const QString bridge = work.filePath(QStringLiteral("geometry-bridge.stl"));
        if (from == QStringLiteral("3mf") || to == QStringLiteral("3mf")) {
            if ((from == QStringLiteral("3mf") && to == QStringLiteral("stl")) ||
                (from == QStringLiteral("stl") && to == QStringLiteral("3mf"))) {
                plan.commands.append(mesh3mfCommand(source, plan.output, workDir));
            } else if (from == QStringLiteral("3mf")) {
                plan.commands.append(mesh3mfCommand(source, bridge, workDir));
                plan.commands.append(blenderCommand(bridge, plan.output, QStringLiteral("stl"), to, workDir));
            } else {
                plan.commands.append(blenderCommand(source, bridge, from, QStringLiteral("stl"), workDir));
                plan.commands.append(mesh3mfCommand(bridge, plan.output, workDir));
            }
        } else {
            plan.commands.append(blenderCommand(source, plan.output, from, to, workDir));
        }
        plan.warnings.append(QStringLiteral("Mesh geometry only. Materials, textures, colors, slicer settings, print profiles and ancillary resources may be lost."));
        plan.warnings.append(QStringLiteral("STL, OBJ and PLY are treated as unitless coordinates. For 3MF conversion, assume millimeters; polygon faces may be triangulated."));
        if (from == QStringLiteral("3mf"))
            plan.warnings.append(QStringLiteral("3MF build instances are flattened into mesh geometry."));
    }

    if (plan.output == source || QFileInfo::exists(plan.output) || QFileInfo(plan.output).isSymLink())
        return failure(QStringLiteral("The output already exists or would replace the original."));
    return plan;
}

} // namespace kconvert

#include "dialog.h"

#include "../core/backend.h"
#include "../core/queue.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMimeData>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace kconvert {
namespace {

enum ItemRole {
    SourceRole = Qt::UserRole,
    OutputRole = Qt::UserRole + 1,
};

constexpr int NameColumn = 0;
constexpr int TypeColumn = 1;
constexpr int SizeColumn = 2;
constexpr int StatusColumn = 3;
constexpr int ResultSizeColumn = 4;

QLabel *plainLabel(const QString &text = {}, QWidget *parent = nullptr)
{
    auto *label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

QIcon themeIcon(const QString &name)
{
    return QIcon::fromTheme(name);
}

QString displaySize(qint64 bytes)
{
    return QLocale::c().formattedDataSize(bytes, 1, QLocale::DataSizeSIFormat);
}

QString fileName(const QString &path)
{
    return QFileInfo(path).fileName();
}

QString compressionCategory(const QStringList &paths)
{
    if (!paths.isEmpty()) {
        const auto mime = QMimeDatabase().mimeTypeForFile(paths.first()).name();
        if (mime.startsWith(QStringLiteral("audio/")) || mime.startsWith(QStringLiteral("video/")))
            return QStringLiteral("media");
    }
    return QStringLiteral("images");
}

bool firstPdfPage(const Format *format)
{
    return format && (format->id == QStringLiteral("docmesh:pdf-png") ||
                      format->id == QStringLiteral("docmesh:pdf-jpg"));
}

bool allPdfPages(const Format *format)
{
    return format && format->folderOutput && format->id.startsWith(QStringLiteral("docmesh:pdf-all-"));
}

class TargetSizeSpinBox final : public QDoubleSpinBox {
public:
    using QDoubleSpinBox::QDoubleSpinBox;

protected:
    QString textFromValue(double value) const override
    {
        QString text = QDoubleSpinBox::textFromValue(value);
        if (decimals() > 0) {
            while (text.endsWith(QLatin1Char('0')))
                text.chop(1);
            const QString point = locale().decimalPoint();
            if (text.endsWith(point))
                text.chop(point.size());
        }
        return text;
    }
};

struct SavedPreset {
    QString key;
    QString name;
    QString formatId;
    Options options;
};

class ConvertDialog final : public QDialog {
public:
    ConvertDialog(const QStringList &paths, const QString &presetId, bool targetSizeOnly)
        : requestedPreset_(presetId), targetSizeOnly_(targetSizeOnly),
          targetCategory_(compressionCategory(paths)),
          targetBytes_(targetCategory_ == QStringLiteral("media") ? 1000000 : 100000), queue_(this)
    {
        setWindowTitle(QStringLiteral("KConvert"));
        setWindowIcon(themeIcon(QStringLiteral("document-save-as")));
        setAcceptDrops(true);
        resize(targetSizeOnly_ ? QSize(620, 550) : QSize(840, 760));
        setMinimumSize(targetSizeOnly_ ? QSize(520, 450) : QSize(550, 525));

        auto *root = new QVBoxLayout(this);
        auto *heading = new QHBoxLayout;
        auto *icon = new QLabel;
        icon->setPixmap(themeIcon(QStringLiteral("document-save-as")).pixmap(40, 40));
        icon->setAccessibleName(QStringLiteral("KConvert"));
        heading->addWidget(icon, 0, Qt::AlignTop);
        auto *titlePanel = new QVBoxLayout;
        auto *title = plainLabel(targetSizeOnly_ ? QStringLiteral("Compress to a file size") : QStringLiteral("Convert files"));
        auto titleFont = title->font();
        titleFont.setPointSizeF(titleFont.pointSizeF() + 5.0);
        titleFont.setBold(true);
        title->setFont(titleFont);
        titlePanel->addWidget(title);
        titlePanel->addWidget(plainLabel(targetSizeOnly_
            ? QStringLiteral("Choose the maximum size for each output. Results are saved beside the originals.")
            : QStringLiteral("Choose the output format and settings. Originals are never overwritten.")));
        heading->addLayout(titlePanel, 1);
        root->addLayout(heading);

        // A splitter allows compact displays to prioritise either the batch or the settings.
        auto *splitter = new QSplitter(Qt::Vertical);
        splitter->setChildrenCollapsible(false);
        splitter->addWidget(createFilesPanel());
        splitter->addWidget(createSettingsPanel());
        splitter->setStretchFactor(0, 1);
        splitter->setStretchFactor(1, 2);
        splitter->setSizes(targetSizeOnly_ ? QList<int>{125, 265} : QList<int>{155, 415});
        root->addWidget(splitter, 1);

        root->addWidget(createProgressPanel());

        auto *buttons = new QHBoxLayout;
        openOutput_ = new QPushButton(themeIcon(QStringLiteral("folder-open")), QStringLiteral("Open output folder"));
        openOutput_->setEnabled(false);
        openOutput_->setVisible(!targetSizeOnly_);
        buttons->addWidget(openOutput_);
        buttons->addStretch();
        close_ = new QPushButton(QStringLiteral("Close"));
        cancel_ = new QPushButton(themeIcon(QStringLiteral("media-playback-stop")), QStringLiteral("Cancel conversion"));
        cancel_->setVisible(false);
        convert_ = new QPushButton(themeIcon(QStringLiteral("document-save-as")), targetSizeOnly_ ? QStringLiteral("Compress") : QStringLiteral("Convert"));
        convert_->setObjectName(QStringLiteral("startConversion"));
        convert_->setDefault(true);
        buttons->addWidget(cancel_);
        buttons->addWidget(close_);
        buttons->addWidget(convert_);
        root->addLayout(buttons);

        connect(add_, &QPushButton::clicked, this, [this] {
            const QStringList picked = QFileDialog::getOpenFileNames(
                this, QStringLiteral("Add files"), initialDirectory(), QStringLiteral("All files (*)"));
            if (!picked.isEmpty())
                addSources(picked);
        });
        connect(remove_, &QPushButton::clicked, this, [this] {
            for (auto *item : files_->selectedItems())
                delete item;
            refreshFormats();
            refreshSelectionButtons();
        });
        connect(files_, &QTreeWidget::itemSelectionChanged, this, [this] { refreshSelectionButtons(); });
        connect(format_, &QComboBox::currentIndexChanged, this, [this](int) {
            requestedPreset_.clear();
            {
                const QSignalBlocker blocker(presets_);
                presets_->setCurrentIndex(0);
            }
            setPresetMessage({});
            refreshFormatOptions();
            refreshSelectionButtons();
        });
        connect(presets_, &QComboBox::currentIndexChanged, this, [this](int index) {
            if (index > 0)
                applyStoredPreset(presets_->itemData(index).toString());
            else
                setPresetMessage({});
            refreshSelectionButtons();
        });
        connect(savePreset_, &QPushButton::clicked, this, [this] { saveCurrentPreset(); });
        connect(removePreset_, &QPushButton::clicked, this, [this] { removeCurrentPreset(); });
        connect(saveQuick_, &QPushButton::clicked, this, [this] { saveQuickDefaults(); });
        connect(resetQuick_, &QPushButton::clicked, this, [this] { resetQuickDefaults(); });
        connect(limitSize_, &QCheckBox::toggled, this, [this] { refreshFormatOptions(); });
        connect(targetUnit_, &QComboBox::currentIndexChanged, this, [this] {
            updateTargetValue();
            refreshTargetHint();
        });
        connect(targetValue_, &QDoubleSpinBox::valueChanged, this, [this](double value) {
            targetBytes_ = qBound<qint64>(1, qRound64(value * targetUnit_->currentData().toDouble()), MaxTargetBytes);
            refreshTargetHint();
            refreshConvertButton();
        });
        connect(allowDownscale_, &QCheckBox::toggled, this, [this] { refreshTargetHint(); });
        connect(beside_, &QRadioButton::toggled, this, [this] { refreshDestination(); });
        connect(custom_, &QRadioButton::toggled, this, [this] { refreshDestination(); });
        connect(destination_, &QLineEdit::textChanged, this, [this] { refreshDestination(); });
        connect(browse_, &QPushButton::clicked, this, [this] {
            const QString selected = QFileDialog::getExistingDirectory(
                this, QStringLiteral("Choose output folder"), destination_->text().isEmpty() ? initialDirectory() : destination_->text());
            if (!selected.isEmpty()) {
                destination_->setText(QDir::cleanPath(selected));
                custom_->setChecked(true);
            }
        });
        connect(convert_, &QPushButton::clicked, this, [this] { startConversion(); });
        connect(cancel_, &QPushButton::clicked, this, [this] { cancelConversion(); });
        connect(close_, &QPushButton::clicked, this, &ConvertDialog::reject);
        connect(openOutput_, &QPushButton::clicked, this, [this] { openOutputFolder(); });
        connect(details_, &QToolButton::toggled, this, [this](bool visible) {
            details_->setArrowType(visible ? Qt::DownArrow : Qt::RightArrow);
            log_->setVisible(visible);
        });

        connect(&queue_, &ConversionQueue::itemStarted, this, [this](int index, int total, const QString &source) {
            if (auto *item = files_->topLevelItem(index))
                setItemStatus(item, QStringLiteral("Converting…"), themeIcon(QStringLiteral("document-save-as")));
            status_->setText(QStringLiteral("Converting %1 of %2: %3").arg(index + 1).arg(total).arg(fileName(source)));
            active_->setRange(0, 0);
            active_->setVisible(true);
        });
        connect(&queue_, &ConversionQueue::activeProgress, this, [this](int value) {
            if (value < 0) {
                active_->setRange(0, 0);
            } else {
                active_->setRange(0, 100);
                active_->setValue(std::clamp(value, 0, 100));
            }
        });
        connect(&queue_, &ConversionQueue::itemFinished, this,
                [this](int index, int, const QString &source, const QString &output, const QString &error) {
            auto *item = files_->topLevelItem(index);
            if (error.isEmpty() && !output.isEmpty()) {
                const QFileInfo resultInfo(output);
                const QLocale numbers(QLocale::English, QLocale::UnitedStates);
                QString exactSize;
                QString resultSummary;
                if (resultInfo.isFile()) {
                    exactSize = QStringLiteral("%1 bytes").arg(numbers.toString(resultInfo.size()));
                    resultSummary = displaySize(resultInfo.size());
                } else if (resultInfo.isDir()) {
                    // A completed multi-page PDF result is a folder. Count its
                    // actual published files and size, rather than the source.
                    const auto entries = QDir(output).entryInfoList(QDir::Files | QDir::NoSymLinks | QDir::NoDotAndDotDot);
                    qint64 bytes = 0;
                    for (const auto &entry : entries)
                        bytes += entry.size();
                    const QString count = allPdfPages(currentFormat())
                        ? QStringLiteral("%1 %2").arg(entries.size()).arg(entries.size() == 1 ? QStringLiteral("page") : QStringLiteral("pages"))
                        : QStringLiteral("%1 %2").arg(entries.size()).arg(entries.size() == 1 ? QStringLiteral("file") : QStringLiteral("files"));
                    exactSize = QStringLiteral("%1, %2 bytes").arg(count, numbers.toString(bytes));
                    resultSummary = QStringLiteral("%1 · %2").arg(count, displaySize(bytes));
                }
                if (item) {
                    setItemStatus(item, QStringLiteral("Done"), themeIcon(QStringLiteral("dialog-positive")),
                                  exactSize.isEmpty() ? output : QStringLiteral("%1 (%2)").arg(output, exactSize));
                    item->setData(NameColumn, OutputRole, output);
                    if (!resultSummary.isEmpty()) {
                        item->setText(ResultSizeColumn, resultSummary);
                        item->setToolTip(ResultSizeColumn, QStringLiteral("%1\n%2").arg(output, exactSize));
                        files_->setColumnHidden(ResultSizeColumn, false);
                    }
                }
                lastOutput_ = output;
                appendLog(exactSize.isEmpty()
                    ? QStringLiteral("Created: %1").arg(output)
                    : QStringLiteral("Created: %1 (%2)").arg(output, exactSize));
            } else {
                const bool wasCancelled = cancelling_ && error.contains(QStringLiteral("cancel"), Qt::CaseInsensitive);
                if (item) {
                    setItemStatus(item, wasCancelled ? QStringLiteral("Cancelled") : QStringLiteral("Failed"),
                                  themeIcon(wasCancelled ? QStringLiteral("media-playback-stop") : QStringLiteral("dialog-error")),
                                  error);
                }
                appendLog(QStringLiteral("%1: %2").arg(fileName(source), error.isEmpty() ? QStringLiteral("No output was produced.") : error));
            }
            refreshSelectionButtons();
        });
        connect(&queue_, &ConversionQueue::progress, this, [this](int completed, int total) {
            progress_->setRange(0, qMax(1, total));
            progress_->setValue(qBound(0, completed, qMax(1, total)));
            progress_->setFormat(QStringLiteral("%1 / %2 files").arg(completed).arg(total));
        });
        connect(&queue_, &ConversionQueue::logMessage, this, [this](const QString &text) { appendLog(text); });
        connect(&queue_, &ConversionQueue::finished, this, [this](int succeeded, int failed, int cancelled) {
            active_->setVisible(false);
            if (cancelled > 0) {
                for (int i = 0; i < files_->topLevelItemCount(); ++i) {
                    auto *item = files_->topLevelItem(i);
                    if (item->text(StatusColumn) == QStringLiteral("Waiting") ||
                        item->text(StatusColumn) == QStringLiteral("Converting…")) {
                        setItemStatus(item, QStringLiteral("Cancelled"), themeIcon(QStringLiteral("media-playback-stop")));
                    }
                }
            }
            status_->setText(QStringLiteral("Finished: %1 succeeded, %2 failed, %3 cancelled.")
                                 .arg(succeeded).arg(failed).arg(cancelled));
            appendLog(status_->text());
            cancelling_ = false;
            setBusy(false);
            if (failed > 0)
                details_->setChecked(true);
            if (closeAfterFinish_) {
                closeAfterFinish_ = false;
                QDialog::reject();
            }
        });

        loadPresets();
        addSources(paths);
        if (paths.isEmpty())
            status_->setText(QStringLiteral("Add files to get started."));
        refreshDestination();
    }

    void reject() override
    {
        if (!queue_.isRunning()) {
            QDialog::reject();
            return;
        }
        const auto answer = QMessageBox::question(
            this, QStringLiteral("Cancel conversion?"),
            QStringLiteral("Conversions are still running. Cancel the remaining work and close KConvert? Any completed output files will be kept."),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer == QMessageBox::Yes) {
            closeAfterFinish_ = true;
            cancelConversion();
        }
    }

protected:
    void dragEnterEvent(QDragEnterEvent *event) override
    {
        const auto urls = event->mimeData()->urls();
        if (!queue_.isRunning() &&
            std::any_of(urls.cbegin(), urls.cend(),
                        [](const auto &url) { return url.isLocalFile(); })) {
            event->acceptProposedAction();
        }
    }

    void dropEvent(QDropEvent *event) override
    {
        if (queue_.isRunning())
            return;
        QStringList paths;
        for (const auto &url : event->mimeData()->urls()) {
            if (url.isLocalFile())
                paths.append(url.toLocalFile());
        }
        if (!paths.isEmpty()) {
            addSources(paths);
            event->acceptProposedAction();
        }
    }

private:
    QWidget *createFilesPanel()
    {
        batchPanel_ = new QGroupBox(QStringLiteral("Files"));
        auto *layout = new QVBoxLayout(batchPanel_);
        files_ = new QTreeWidget;
        files_->setObjectName(QStringLiteral("batchFiles"));
        files_->setAccessibleName(QStringLiteral("Files selected for conversion"));
        files_->setRootIsDecorated(false);
        files_->setItemsExpandable(false);
        files_->setAlternatingRowColors(true);
        files_->setUniformRowHeights(true);
        files_->setSelectionMode(QAbstractItemView::ExtendedSelection);
        files_->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Detected type"), QStringLiteral("Size"), QStringLiteral("Status"), QStringLiteral("Result")});
        files_->header()->setSectionResizeMode(NameColumn, QHeaderView::Stretch);
        files_->header()->setSectionResizeMode(TypeColumn, QHeaderView::ResizeToContents);
        files_->header()->setSectionResizeMode(SizeColumn, QHeaderView::ResizeToContents);
        files_->header()->setSectionResizeMode(StatusColumn, QHeaderView::ResizeToContents);
        files_->header()->setSectionResizeMode(ResultSizeColumn, QHeaderView::ResizeToContents);
        files_->header()->setStretchLastSection(false);
        files_->setColumnHidden(ResultSizeColumn, true);
        files_->setMinimumHeight(83);
        layout->addWidget(files_, 1);

        auto *actions = new QHBoxLayout;
        add_ = new QPushButton(themeIcon(QStringLiteral("list-add")), QStringLiteral("Add files…"));
        remove_ = new QPushButton(themeIcon(QStringLiteral("list-remove")), QStringLiteral("Remove selected"));
        remove_->setEnabled(false);
        fileCount_ = plainLabel(QStringLiteral("No files selected"));
        actions->addWidget(add_);
        actions->addWidget(remove_);
        actions->addStretch();
        actions->addWidget(fileCount_);
        layout->addLayout(actions);
        if (targetSizeOnly_) {
            add_->hide();
            remove_->hide();
        }
        return batchPanel_;
    }

    QWidget *createSettingsPanel()
    {
        auto *scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

        settingsPanel_ = new QWidget;
        auto *layout = new QVBoxLayout(settingsPanel_);
        layout->setContentsMargins(0, 0, 0, 0);

        auto *formatGroup = new QGroupBox(QStringLiteral("Format and options"));
        auto *form = new QFormLayout(formatGroup);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        format_ = new QComboBox;
        format_->setObjectName(QStringLiteral("outputFormat"));
        format_->setAccessibleName(QStringLiteral("Output format"));
        form->addRow(QStringLiteral("Convert to:"), format_);
        formatMessage_ = plainLabel();
        form->addRow(formatMessage_);

        presetField_ = new QWidget;
        auto *presetLayout = new QHBoxLayout(presetField_);
        presetLayout->setContentsMargins(0, 0, 0, 0);
        presets_ = new QComboBox;
        presets_->setAccessibleName(QStringLiteral("Saved conversion presets"));
        savePreset_ = new QPushButton(themeIcon(QStringLiteral("document-save")), QStringLiteral("Save…"));
        savePreset_->setToolTip(QStringLiteral("Save the current format and options as a reusable preset"));
        removePreset_ = new QPushButton(themeIcon(QStringLiteral("list-remove")), QStringLiteral("Remove"));
        removePreset_->setToolTip(QStringLiteral("Delete the selected saved preset"));
        presetLayout->addWidget(presets_, 1);
        presetLayout->addWidget(savePreset_);
        presetLayout->addWidget(removePreset_);
        form->addRow(QStringLiteral("Preset:"), presetField_);
        presetMessage_ = plainLabel();
        form->addRow(presetMessage_);
        presetMessage_->hide();

        quickField_ = new QWidget;
        auto *quickLayout = new QHBoxLayout(quickField_);
        quickLayout->setContentsMargins(0, 0, 0, 0);
        quickStatus_ = plainLabel(QStringLiteral("Standard defaults"));
        quickStatus_->setAccessibleName(QStringLiteral("Quick conversion defaults status"));
        saveQuick_ = new QPushButton(themeIcon(QStringLiteral("document-save")), QStringLiteral("Set as defaults"));
        saveQuick_->setObjectName(QStringLiteral("saveQuickDefaults"));
        saveQuick_->setAccessibleName(QStringLiteral("Set current options as quick conversion defaults"));
        saveQuick_->setToolTip(QStringLiteral("Use these format options for quick actions in Dolphin and on the desktop. Quick actions run immediately and save beside the source files."));
        resetQuick_ = new QPushButton(themeIcon(QStringLiteral("edit-undo")), QStringLiteral("Reset"));
        resetQuick_->setObjectName(QStringLiteral("resetQuickDefaults"));
        resetQuick_->setAccessibleName(QStringLiteral("Reset quick conversion defaults"));
        resetQuick_->setToolTip(QStringLiteral("Restore standard quick conversion options for this format."));
        quickLayout->addWidget(quickStatus_, 1);
        quickLayout->addWidget(saveQuick_);
        quickLayout->addWidget(resetQuick_);
        form->addRow(QStringLiteral("Quick actions:"), quickField_);

        limitSize_ = new QCheckBox(QStringLiteral("Limit output file size"));
        limitSize_->setObjectName(QStringLiteral("limitOutputSize"));
        limitSize_->setChecked(targetSizeOnly_);
        limitSize_->setToolTip(QStringLiteral("Compress each file so its output is no larger than your chosen limit. If this is impossible, no output is saved."));
        form->addRow(QStringLiteral("Size mode:"), limitSize_);

        targetRow_ = new QWidget;
        auto *targetLayout = new QHBoxLayout(targetRow_);
        targetLayout->setContentsMargins(0, 0, 0, 0);
        targetValue_ = new TargetSizeSpinBox;
        targetValue_->setObjectName(QStringLiteral("targetSizeValue"));
        targetValue_->setAccessibleName(QStringLiteral("Maximum output file size"));
        targetValue_->setLocale(QLocale::c());
        targetUnit_ = new QComboBox;
        targetUnit_->setObjectName(QStringLiteral("targetSizeUnit"));
        targetUnit_->setAccessibleName(QStringLiteral("File size unit"));
        targetUnit_->addItem(QStringLiteral("MB"), qint64(1000000));
        targetUnit_->addItem(QStringLiteral("KB"), qint64(1000));
        targetUnit_->addItem(QStringLiteral("Bytes"), qint64(1));
        const qint64 defaultUnit = targetCategory_ == QStringLiteral("media") ? 1000000 : 1000;
        targetUnit_->setCurrentIndex(targetUnit_->findData(defaultUnit));
        if (targetSizeOnly_) {
            QSettings settings;
            settings.beginGroup(QStringLiteral("CompressionDialog"));
            settings.beginGroup(targetCategory_);
            targetBytes_ = qBound<qint64>(1, settings.value(QStringLiteral("lastTargetBytes"), targetBytes_).toLongLong(), MaxTargetBytes);
            const int lastUnit = targetUnit_->findData(settings.value(QStringLiteral("lastTargetUnit"), defaultUnit).toLongLong());
            if (lastUnit >= 0)
                targetUnit_->setCurrentIndex(lastUnit);
        }
        targetUnit_->setToolTip(QStringLiteral("Decimal units: 1 MB = 1,000,000 bytes; 1 KB = 1,000 bytes."));
        targetLayout->addWidget(targetValue_, 1);
        targetLayout->addWidget(targetUnit_);
        form->addRow(QStringLiteral("Maximum per file:"), targetRow_);
        updateTargetValue();

        allowDownscale_ = new QCheckBox(QStringLiteral("Allow reducing dimensions if needed"));
        allowDownscale_->setObjectName(QStringLiteral("allowTargetDownscale"));
        allowDownscale_->setChecked(false);
        allowDownscale_->setToolTip(QStringLiteral("If compression alone cannot meet the limit, allow the converter to reduce image or video dimensions. This is off by default."));
        form->addRow(QStringLiteral("Resize to fit:"), allowDownscale_);
        targetHint_ = plainLabel();
        targetHint_->setObjectName(QStringLiteral("targetSizeHint"));
        form->addRow(targetHint_);

        // Optional rows are shown according to the actual selected format's capabilities.
        quality_ = new QSpinBox;
        quality_->setRange(1, 100);
        quality_->setValue(85);
        quality_->setSuffix(QStringLiteral(" %"));
        quality_->setAccessibleName(QStringLiteral("Output quality"));
        quality_->setToolTip(QStringLiteral("Higher values favour quality over smaller files; the exact scale depends on the converter."));
        form->addRow(QStringLiteral("Quality:"), quality_);

        resize_ = new QWidget;
        auto *sizeRow = new QHBoxLayout(resize_);
        sizeRow->setContentsMargins(0, 0, 0, 0);
        width_ = new QSpinBox;
        height_ = new QSpinBox;
        for (auto *spin : {width_, height_}) {
            spin->setRange(0, 32768);
            spin->setSpecialValueText(QStringLiteral("Auto"));
            spin->setSuffix(QStringLiteral(" px"));
            spin->setToolTip(QStringLiteral("0 (Auto) lets the converter preserve the original size or aspect ratio."));
        }
        width_->setAccessibleName(QStringLiteral("Maximum output width"));
        height_->setAccessibleName(QStringLiteral("Maximum output height"));
        sizeRow->addWidget(plainLabel(QStringLiteral("Width")));
        sizeRow->addWidget(width_, 1);
        sizeRow->addWidget(plainLabel(QStringLiteral("Height")));
        sizeRow->addWidget(height_, 1);
        form->addRow(QStringLiteral("Resize:"), resize_);

        metadata_ = new QCheckBox(QStringLiteral("Keep metadata where supported"));
        metadata_->setChecked(true);
        metadata_->setToolTip(QStringLiteral("Some output formats cannot preserve all source metadata. Turn this off to strip optional metadata."));
        form->addRow(QStringLiteral("Metadata:"), metadata_);

        bitrate_ = new QSpinBox;
        bitrate_->setRange(0, 100000);
        bitrate_->setSpecialValueText(QStringLiteral("Auto"));
        bitrate_->setSuffix(QStringLiteral(" kb/s"));
        bitrate_->setAccessibleName(QStringLiteral("Output bitrate"));
        form->addRow(QStringLiteral("Bitrate:"), bitrate_);

        codec_ = new QComboBox;
        codec_->setAccessibleName(QStringLiteral("Output codec"));
        form->addRow(QStringLiteral("Codec:"), codec_);

        acceleration_ = new QCheckBox(QStringLiteral("Use hardware acceleration when available"));
        acceleration_->setToolTip(QStringLiteral("Only enabled for converters that can offer supported hardware acceleration."));
        form->addRow(QStringLiteral("Acceleration:"), acceleration_);

        speed_ = new QComboBox;
        speed_->setObjectName(QStringLiteral("encodingSpeed"));
        speed_->setAccessibleName(QStringLiteral("Encoding speed"));
        speed_->addItem(QStringLiteral("Fast"), QStringLiteral("fast"));
        speed_->addItem(QStringLiteral("Balanced (recommended)"), QStringLiteral("balanced"));
        speed_->addItem(QStringLiteral("Quality"), QStringLiteral("quality"));
        speed_->setCurrentIndex(1);
        speed_->setToolTip(QStringLiteral("Fast uses quicker encoding. Quality spends more time on compression efficiency. Your chosen quality and file size limits still apply."));
        form->addRow(QStringLiteral("Encoding speed:"), speed_);

        form_ = form;
        layout->addWidget(formatGroup);

        destinationGroup_ = new QGroupBox(QStringLiteral("Output location"));
        auto *destLayout = new QVBoxLayout(destinationGroup_);
        beside_ = new QRadioButton(QStringLiteral("Next to each original file"));
        beside_->setChecked(true);
        custom_ = new QRadioButton(QStringLiteral("Choose a folder for all converted files"));
        destLayout->addWidget(beside_);
        destLayout->addWidget(custom_);
        auto *pathRow = new QHBoxLayout;
        destination_ = new QLineEdit;
        destination_->setAccessibleName(QStringLiteral("Output folder"));
        destination_->setPlaceholderText(QStringLiteral("Select an existing folder"));
        browse_ = new QPushButton(themeIcon(QStringLiteral("folder-open")), QStringLiteral("Browse…"));
        pathRow->addWidget(destination_, 1);
        pathRow->addWidget(browse_);
        destLayout->addLayout(pathRow);
        destinationMessage_ = plainLabel();
        destLayout->addWidget(destinationMessage_);
        layout->addWidget(destinationGroup_);
        if (targetSizeOnly_)
            destinationGroup_->hide();
        layout->addStretch();
        scroll->setWidget(settingsPanel_);
        return scroll;
    }

    QWidget *createProgressPanel()
    {
        auto *panel = new QWidget;
        auto *layout = new QVBoxLayout(panel);
        layout->setContentsMargins(0, 0, 0, 0);
        status_ = plainLabel(QStringLiteral("Ready to convert."));
        status_->setObjectName(QStringLiteral("conversionStatus"));
        layout->addWidget(status_);

        progress_ = new QProgressBar;
        progress_->setRange(0, 1);
        progress_->setValue(0);
        progress_->setFormat(QStringLiteral("No conversions started"));
        progress_->setAccessibleName(QStringLiteral("Batch conversion progress"));
        layout->addWidget(progress_);

        active_ = new QProgressBar;
        active_->setAccessibleName(QStringLiteral("Current file progress"));
        active_->setFormat(QStringLiteral("Current file: %p%"));
        active_->setVisible(false);
        layout->addWidget(active_);

        details_ = new QToolButton;
        details_->setText(QStringLiteral("Conversion details"));
        details_->setCheckable(true);
        details_->setArrowType(Qt::RightArrow);
        details_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        layout->addWidget(details_, 0, Qt::AlignLeft);
        log_ = new QPlainTextEdit;
        log_->setReadOnly(true);
        log_->setAccessibleName(QStringLiteral("Conversion log"));
        log_->setMaximumBlockCount(1500);
        log_->setMaximumHeight(130);
        log_->setVisible(false);
        layout->addWidget(log_);
        // The small compression picker needs no idle progress bars or log controls.
        // Reveal them when work starts (or an error needs attention).
        if (targetSizeOnly_) {
            progress_->hide();
            details_->hide();
        }
        return panel;
    }

    QString initialDirectory() const
    {
        if (files_->topLevelItemCount() > 0)
            return QFileInfo(files_->topLevelItem(0)->data(NameColumn, SourceRole).toString()).absolutePath();
        return QDir::homePath();
    }

    QStringList sources() const
    {
        QStringList result;
        for (int i = 0; i < files_->topLevelItemCount(); ++i)
            result.append(files_->topLevelItem(i)->data(NameColumn, SourceRole).toString());
        return result;
    }

    void addSources(const QStringList &paths)
    {
        QStringList existing = sources();
        QStringList skipped;
        for (const auto &path : paths) {
            const QFileInfo info(path);
            if (!info.isFile() || !info.isReadable()) {
                skipped.append(path);
                continue;
            }
            const QString normalized = QDir::cleanPath(info.absoluteFilePath());
            if (existing.contains(normalized))
                continue;
            existing.append(normalized);
            const auto mime = QMimeDatabase().mimeTypeForFile(info);
            auto *item = new QTreeWidgetItem({info.fileName(), mime.name(), displaySize(info.size()), QStringLiteral("Ready")});
            item->setData(NameColumn, SourceRole, normalized);
            item->setToolTip(NameColumn, normalized);
            item->setToolTip(TypeColumn, mime.name());
            item->setTextAlignment(SizeColumn, Qt::AlignVCenter | Qt::AlignRight);
            item->setIcon(NameColumn, QIcon::fromTheme(mime.iconName(), QIcon::fromTheme(mime.genericIconName())));
            files_->addTopLevelItem(item);
        }
        for (const auto &path : skipped)
            appendLog(QStringLiteral("Skipped unreadable or non-regular file: %1").arg(path));
        if (!skipped.isEmpty()) {
            status_->setText(QStringLiteral("%1 unreadable or unsupported path(s) skipped.").arg(skipped.size()));
            details_->show();
            details_->setChecked(true);
        }
        refreshFormats();
        refreshSelectionButtons();
    }

    int formatIndexFor(const QString &preset) const
    {
        if (preset.isEmpty())
            return -1;
        const QString normalized = normalizedPresetId(preset, formats_);
        for (int i = 0; i < formats_.size(); ++i) {
            if (formats_.at(i).id == normalized || formats_.at(i).id.compare(preset, Qt::CaseInsensitive) == 0)
                return i;
        }
        return -1;
    }

    const Format *currentFormat() const
    {
        const int index = format_->currentIndex();
        return index >= 0 && index < formats_.size() ? &formats_.at(index) : nullptr;
    }

    void refreshFormats()
    {
        const QString old = currentFormat() ? currentFormat()->id : QString();
        const auto selected = sources();
        formats_ = selected.isEmpty() ? QList<Format>() : commonFormats(selected);
        if (targetSizeOnly_)
            formats_.removeIf([](const Format &format) { return !format.sizeTarget || format.folderOutput; });
        const QSignalBlocker blocker(format_);
        format_->clear();
        for (const auto &candidate : formats_) {
            const QString label = candidate.available ? candidate.label : candidate.label + QStringLiteral(" (unavailable)");
            format_->addItem(label, candidate.id);
            format_->setItemData(format_->count() - 1,
                                 candidate.available
                                     ? QStringLiteral("Converter: %1").arg(candidate.backend)
                                     : candidate.unavailableReason,
                                 Qt::ToolTipRole);
        }
        const QString preferred = requestedPreset_.isEmpty() ? old : requestedPreset_;
        int wanted = formatIndexFor(preferred);
        if (wanted < 0 && requestedPreset_.isEmpty() && targetSizeOnly_ && !selected.isEmpty()) {
            QString suffix = QFileInfo(selected.first()).suffix().toLower();
            if (suffix == QStringLiteral("jpg")) suffix = QStringLiteral("jpeg");
            const bool sameType = std::all_of(selected.cbegin(), selected.cend(), [&suffix](const QString &source) {
                QString ext = QFileInfo(source).suffix().toLower();
                if (ext == QStringLiteral("jpg")) ext = QStringLiteral("jpeg");
                return ext == suffix;
            });
            if (sameType) {
                const int sameFormat = formatIndexFor(suffix);
                if (sameFormat >= 0 && formats_.at(sameFormat).available)
                    wanted = sameFormat;
            }
        }
        if (wanted < 0 && requestedPreset_.isEmpty()) {
            for (int i = 0; i < formats_.size(); ++i) {
                if (formats_.at(i).available) {
                    wanted = i;
                    break;
                }
            }
            if (wanted < 0 && !formats_.isEmpty())
                wanted = 0;
        }
        format_->setCurrentIndex(wanted);
        refreshFormatOptions();
    }

    void refreshFormatOptions()
    {
        const Format *selected = currentFormat();
        const bool available = selected && selected->available;
        auto showRow = [this](QWidget *field, bool visible) {
            // setRowVisible is provided by Qt 6.4; hide both label and field
            // manually to support distributions shipping older Qt 6.
            if (auto *label = form_->labelForField(field))
                label->setVisible(visible);
            field->setVisible(visible);
        };
        const bool capped = limitSize_->isChecked();
        const bool sizeSupported = selected && selected->sizeTarget && !selected->folderOutput;
        const bool folderOutput = selected && selected->folderOutput;
        showRow(presetField_, !targetSizeOnly_);
        if (targetSizeOnly_)
            presetMessage_->hide();
        showRow(quickField_, !targetSizeOnly_);
        showRow(limitSize_, !targetSizeOnly_ && (sizeSupported || capped || folderOutput));
        limitSize_->setEnabled(!targetSizeOnly_ && (sizeSupported || capped));
        limitSize_->setToolTip(folderOutput
            ? QStringLiteral("Strict file-size limits cannot be applied to multi-page folders. Choose first-page JPEG for a single-file limit.")
            : QStringLiteral("Compress each file so its output is no larger than your chosen limit. If this is impossible, no output is saved."));
        showRow(targetRow_, capped && sizeSupported);
        showRow(allowDownscale_, capped && sizeSupported && selected->sizeTargetDownscale);
        targetHint_->setVisible(capped);
        refreshTargetHint();
        showRow(quality_, !targetSizeOnly_ && selected && selected->quality);
        if (auto *label = qobject_cast<QLabel *>(form_->labelForField(quality_)))
            label->setText(capped ? QStringLiteral("Max. quality:") : QStringLiteral("Quality:"));
        quality_->setToolTip(capped
            ? QStringLiteral("Maximum quality to try. The converter may lower quality to meet the size limit.")
            : QStringLiteral("Higher values favour quality over smaller files; the exact scale depends on the converter."));
        showRow(resize_, !targetSizeOnly_ && selected && selected->resize);
        showRow(metadata_, !targetSizeOnly_ && selected && selected->metadata);
        showRow(bitrate_, !targetSizeOnly_ && !capped && selected && selected->bitrate);
        showRow(codec_, !targetSizeOnly_ && selected && selected->codec);
        showRow(acceleration_, !targetSizeOnly_ && !capped && selected && selected->acceleration);
        showRow(speed_, selected && selected->speedControl);

        const QString oldCodec = codec_->currentData().toString();
        {
            const QSignalBlocker blocker(codec_);
            codec_->clear();
            codec_->addItem(QStringLiteral("Auto (recommended)"), QString());
            if (selected) {
                for (const auto &codec : selected->codecs)
                    codec_->addItem(codec, codec);
            }
            const auto match = codec_->findData(oldCodec);
            codec_->setCurrentIndex(match < 0 ? 0 : match);
        }

        if (files_->topLevelItemCount() == 0)
            formatMessage_->setText(QStringLiteral("Select files to see compatible output formats."));
        else if (!requestedPreset_.isEmpty() && !selected)
            formatMessage_->setText(QStringLiteral("The requested format “%1” is not compatible with this selection. Choose another format.").arg(requestedPreset_));
        else if (formats_.isEmpty())
            formatMessage_->setText(targetSizeOnly_
                ? QStringLiteral("No common format supports a guaranteed size limit for these files.")
                : QStringLiteral("No common output format. Select files of compatible types or remove unsupported files."));
        else if (!selected)
            formatMessage_->setText(QStringLiteral("Choose an output format."));
        else if (!available)
            formatMessage_->setText(selected->unavailableReason.isEmpty()
                                        ? QStringLiteral("Required converter is not installed or does not support this format.")
                                        : selected->unavailableReason);
        else if (allPdfPages(selected))
            formatMessage_->setText(capped
                ? QStringLiteral("All PDF pages will be exported as separate images. Turn off the size limit to export the folder, or choose first-page JPEG.")
                : QStringLiteral("All PDF pages will be exported as separate images in a new folder. A strict size limit is not supported for the whole folder."));
        else if (firstPdfPage(selected))
            formatMessage_->setText(QStringLiteral("Only the first PDF page is rendered as one image."));
        else
            formatMessage_->setText(QStringLiteral("Ready to convert locally."));

        format_->setEnabled(!queue_.isRunning() && !formats_.isEmpty());
        savePreset_->setEnabled(!queue_.isRunning() && available && (!capped || sizeSupported));
        refreshQuickDefaults();
        refreshDestination();
    }

    void updateTargetValue()
    {
        const qint64 unit = targetUnit_->currentData().toLongLong();
        if (unit <= 0)
            return;
        const int decimals = unit == 1000000 ? 6 : unit == 1000 ? 3 : 0;
        const QSignalBlocker blocker(targetValue_);
        targetValue_->setDecimals(decimals);
        targetValue_->setRange(1.0 / double(unit), double(MaxTargetBytes) / double(unit));
        targetValue_->setSingleStep(unit == 1000000 ? 0.1 : unit == 1000 ? 1.0 : 1.0);
        targetValue_->setValue(double(targetBytes_) / double(unit));
    }

    void setTargetBytes(qint64 bytes)
    {
        targetBytes_ = qBound<qint64>(1, bytes, MaxTargetBytes);
        // Keep the user's current unit; each unit can express every whole byte exactly.
        updateTargetValue();
        refreshTargetHint();
    }

    void refreshTargetHint()
    {
        if (!targetHint_)
            return;
        const auto *selected = currentFormat();
        if (!selected || !selected->sizeTarget || selected->folderOutput) {
            targetHint_->setText(selected && selected->folderOutput
                ? QStringLiteral("A multi-page output folder cannot use a strict size limit. Turn it off or select first-page JPEG.")
                : QStringLiteral("Choose a supported format to use a size limit."));
            return;
        }
        const QString count = QLocale(QLocale::English, QLocale::UnitedStates).toString(targetBytes_);
        QString message = QStringLiteral("At most %1 bytes per file (decimal KB/MB). Smaller results are allowed. If the limit cannot be met, no result is saved.").arg(count);
        if (selected->sizeTargetDownscale && !allowDownscale_->isChecked())
            message += QStringLiteral(" Automatic downscaling is off.");
        if (selected->acceleration)
            message += QStringLiteral(" Size limits use software encoding for more predictable bitrate control.");
        if (targetSizeOnly_ && selected->quality)
            message += QStringLiteral(" Maximum quality: 85%.");
        if (firstPdfPage(selected))
            message += QStringLiteral(" Applies to the first PDF page only.");
        targetHint_->setText(message);
    }

    Options currentOptions() const
    {
        Options options;
        const auto *selected = currentFormat();
        if (!selected)
            return options;
        const bool capped = limitSize_->isChecked() && selected->sizeTarget && !selected->folderOutput;
        if (selected->quality && !targetSizeOnly_)
            options.quality = quality_->value();
        if (selected->resize && !targetSizeOnly_) {
            options.width = width_->value();
            options.height = height_->value();
        }
        if (selected->metadata && !targetSizeOnly_)
            options.keepMetadata = metadata_->isChecked();
        if (selected->bitrate && !targetSizeOnly_ && !capped)
            options.bitrateKbps = bitrate_->value();
        if (selected->codec && !targetSizeOnly_)
            options.codec = codec_->currentData().toString();
        if (selected->acceleration && !targetSizeOnly_ && !capped)
            options.hardwareAcceleration = acceleration_->isChecked();
        if (selected->speedControl)
            options.speedPreset = speed_->currentData().toString();
        if (capped) {
            options.targetBytes = targetBytes_;
            options.allowDownscale = selected->sizeTargetDownscale && allowDownscale_->isChecked();
        }
        return options;
    }

    bool destinationValid() const
    {
        if (!custom_->isChecked())
            return true;
        const QFileInfo info(destination_->text());
        return !destination_->text().isEmpty() && info.isAbsolute() && info.isDir() && info.isWritable();
    }

    void refreshDestination()
    {
        const bool isCustom = custom_->isChecked();
        destination_->setEnabled(isCustom && !queue_.isRunning());
        browse_->setEnabled(!queue_.isRunning());
        const bool pages = allPdfPages(currentFormat());
        if (!isCustom)
            destinationMessage_->setText(pages
                ? QStringLiteral("Each PDF gets a new folder beside it (Report.pdf → Report-pages). Existing folders are never replaced.")
                : QStringLiteral("Results are saved beside their source files using unique names."));
        else if (destinationValid())
            destinationMessage_->setText(pages
                ? QStringLiteral("A separate folder for each PDF is created here (Report.pdf → Report-pages), without replacing existing folders.")
                : QStringLiteral("Results will be saved here without replacing any existing files."));
        else
            destinationMessage_->setText(QStringLiteral("Choose an existing, writable output folder."));
        refreshConvertButton();
    }

    void refreshConvertButton()
    {
        if (!convert_)
            return;
        const auto *selected = currentFormat();
        const bool capped = limitSize_->isChecked();
        convert_->setText(capped ? QStringLiteral("Compress") : QStringLiteral("Convert"));
        convert_->setEnabled(!queue_.isRunning() && files_->topLevelItemCount() > 0 &&
                             selected && selected->available && (!capped || (selected->sizeTarget && !selected->folderOutput)) &&
                             (!capped || targetBytes_ > 0) && destinationValid());
    }

    void refreshSelectionButtons()
    {
        const bool busy = queue_.isRunning();
        const int count = files_->topLevelItemCount();
        fileCount_->setText(count == 1 ? QStringLiteral("1 file") : QStringLiteral("%1 files").arg(count));
        // A context-menu entry starts with selected files; a standalone invocation
        // may not, so retain a way to add files in the compact window if needed.
        if (targetSizeOnly_)
            add_->setVisible(count == 0);
        remove_->setEnabled(!busy && !files_->selectedItems().isEmpty());
        removePreset_->setEnabled(!busy && presets_->currentIndex() > 0);
        openOutput_->setEnabled(!lastOutput_.isEmpty());
        openOutput_->setVisible(!targetSizeOnly_ || !lastOutput_.isEmpty());
        refreshConvertButton();
    }

    void setItemStatus(QTreeWidgetItem *item, const QString &text, const QIcon &icon = {}, const QString &detail = {})
    {
        item->setText(StatusColumn, text);
        item->setIcon(StatusColumn, icon);
        item->setToolTip(StatusColumn, detail.isEmpty() ? text : detail);
    }

    void setBusy(bool busy)
    {
        // Keep the batch list selectable, but disable operations that alter the queue.
        add_->setEnabled(!busy);
        remove_->setEnabled(!busy && !files_->selectedItems().isEmpty());
        settingsPanel_->setEnabled(!busy);
        cancel_->setVisible(busy);
        cancel_->setEnabled(busy && !cancelling_);
        if (!busy) {
            refreshFormatOptions();
            refreshDestination();
            refreshSelectionButtons();
        }
        convert_->setVisible(!busy);
        refreshConvertButton();
    }

    void appendLog(const QString &text)
    {
        if (!text.isEmpty())
            log_->appendPlainText(text);
    }

    void startConversion()
    {
        if (queue_.isRunning() || !destinationValid())
            return;
        const auto *selected = currentFormat();
        const auto batch = sources();
        if (!selected || !selected->available || batch.isEmpty() ||
            (limitSize_->isChecked() && (!selected->sizeTarget || selected->folderOutput)))
            return;
        const Format output = *selected;
        const Options options = currentOptions();
        const QString destination = !targetSizeOnly_ && custom_->isChecked() ? QDir::cleanPath(destination_->text()) : QString();
        if (targetSizeOnly_ && options.targetBytes > 0) {
            // Remember only the size and unit explicitly used for custom compression,
            // not a destination path or any ordinary conversion defaults.
            QSettings settings;
            settings.beginGroup(QStringLiteral("CompressionDialog"));
            settings.beginGroup(targetCategory_);
            settings.setValue(QStringLiteral("lastTargetBytes"), options.targetBytes);
            settings.setValue(QStringLiteral("lastTargetUnit"), targetUnit_->currentData());
            settings.endGroup();
            settings.endGroup();
            settings.sync();
        }

        for (int i = 0; i < files_->topLevelItemCount(); ++i) {
            auto *item = files_->topLevelItem(i);
            setItemStatus(item, QStringLiteral("Waiting"));
            item->setData(NameColumn, OutputRole, QVariant());
            item->setText(ResultSizeColumn, {});
            item->setToolTip(ResultSizeColumn, {});
        }
        files_->setColumnHidden(ResultSizeColumn, true);
        lastOutput_.clear();
        openOutput_->setEnabled(false);
        openOutput_->setVisible(!targetSizeOnly_);
        progress_->show();
        details_->show();
        log_->clear();
        status_->setText(QStringLiteral("Preparing %1 file(s)…").arg(batch.size()));
        progress_->setRange(0, batch.size());
        progress_->setValue(0);
        progress_->setFormat(QStringLiteral("0 / %1 files").arg(batch.size()));
        cancelling_ = false;
        closeAfterFinish_ = false;
        setBusy(true);
        convert_->setEnabled(false);
        queue_.start(batch, output, options, destination);
    }

    void cancelConversion()
    {
        if (!queue_.isRunning() || cancelling_)
            return;
        cancelling_ = true;
        cancel_->setEnabled(false);
        status_->setText(QStringLiteral("Cancelling… Completed files will be kept."));
        queue_.cancel();
    }

    void openOutputFolder()
    {
        QString output;
        const auto selection = files_->selectedItems();
        if (selection.size() == 1)
            output = selection.first()->data(NameColumn, OutputRole).toString();
        if (output.isEmpty())
            output = lastOutput_;
        if (output.isEmpty())
            return;
        QFileInfo info(output);
        const QString folder = info.isDir() ? info.absoluteFilePath() : info.absolutePath();
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
            QMessageBox::warning(this, QStringLiteral("Open folder"), QStringLiteral("Could not open the output folder."));
    }

    QList<SavedPreset> readPresets() const
    {
        QSettings settings;
        settings.beginGroup(QStringLiteral("UserPresets"));
        QList<SavedPreset> presets;
        for (const QString &key : settings.childGroups()) {
            settings.beginGroup(key);
            SavedPreset p;
            p.key = key;
            p.name = settings.value(QStringLiteral("name")).toString();
            p.formatId = settings.value(QStringLiteral("format")).toString();
            p.options.quality = qBound(1, settings.value(QStringLiteral("quality"), 85).toInt(), 100);
            p.options.width = qBound(0, settings.value(QStringLiteral("width"), 0).toInt(), 32768);
            p.options.height = qBound(0, settings.value(QStringLiteral("height"), 0).toInt(), 32768);
            p.options.keepMetadata = settings.value(QStringLiteral("keepMetadata"), true).toBool();
            p.options.bitrateKbps = qBound(0, settings.value(QStringLiteral("bitrateKbps"), 0).toInt(), 100000);
            p.options.codec = settings.value(QStringLiteral("codec")).toString();
            p.options.hardwareAcceleration = settings.value(QStringLiteral("hardwareAcceleration"), false).toBool();
            p.options.targetBytes = qBound<qint64>(0, settings.value(QStringLiteral("targetBytes"), 0).toLongLong(), MaxTargetBytes);
            p.options.allowDownscale = settings.value(QStringLiteral("allowDownscale"), false).toBool();
            p.options.speedPreset = settings.value(QStringLiteral("speedPreset"), QStringLiteral("balanced")).toString();
            if (!p.name.isEmpty() && !p.formatId.isEmpty())
                presets.append(p);
            settings.endGroup();
        }
        std::sort(presets.begin(), presets.end(), [](const auto &a, const auto &b) {
            return a.name.localeAwareCompare(b.name) < 0;
        });
        return presets;
    }

    void loadPresets(const QString &selectKey = {})
    {
        const auto saved = readPresets();
        const QSignalBlocker blocker(presets_);
        presets_->clear();
        presets_->addItem(QStringLiteral("Custom settings"), QString());
        for (const auto &preset : saved)
            presets_->addItem(preset.name, preset.key);
        const int index = presets_->findData(selectKey);
        presets_->setCurrentIndex(index < 0 ? 0 : index);
        removePreset_->setEnabled(presets_->currentIndex() > 0);
        setPresetMessage({});
    }

    void setPresetMessage(const QString &message)
    {
        presetMessage_->setText(message);
        presetMessage_->setVisible(!message.isEmpty());
    }

    void applyStoredPreset(const QString &key)
    {
        const auto saved = readPresets();
        const auto it = std::find_if(saved.cbegin(), saved.cend(), [&key](const auto &p) { return p.key == key; });
        if (it == saved.cend())
            return;
        const auto preset = *it;
        const int index = formatIndexFor(preset.formatId);
        if (index < 0) {
            requestedPreset_ = preset.formatId;
            {
                const QSignalBlocker blocker(format_);
                format_->setCurrentIndex(-1);
            }
            refreshFormatOptions();
            setPresetMessage(QStringLiteral("Choose compatible files or select a different output format."));
            return;
        }
        requestedPreset_.clear();
        {
            const QSignalBlocker blocker(format_);
            format_->setCurrentIndex(index);
        }
        refreshFormatOptions();
        quality_->setValue(preset.options.quality);
        width_->setValue(preset.options.width);
        height_->setValue(preset.options.height);
        metadata_->setChecked(preset.options.keepMetadata);
        bitrate_->setValue(preset.options.bitrateKbps);
        const int codecIndex = codec_->findData(preset.options.codec);
        codec_->setCurrentIndex(codecIndex < 0 ? 0 : codecIndex);
        acceleration_->setChecked(preset.options.hardwareAcceleration);
        const auto speedIndex = speed_->findData(preset.options.speedPreset);
        speed_->setCurrentIndex(speedIndex < 0 ? 1 : speedIndex);
        if (preset.options.targetBytes > 0)
            setTargetBytes(preset.options.targetBytes);
        allowDownscale_->setChecked(preset.options.allowDownscale);
        limitSize_->setChecked(preset.options.targetBytes > 0);
        refreshFormatOptions();
        setPresetMessage(codecIndex < 0 && !preset.options.codec.isEmpty()
                                    ? QStringLiteral("Preset applied, but its codec is unavailable here. Auto codec selected.")
                                    : QStringLiteral("Preset applied. You can adjust any setting before converting."));
    }

    void saveCurrentPreset()
    {
        const auto *selected = currentFormat();
        if (!selected || !selected->available || (limitSize_->isChecked() && (!selected->sizeTarget || selected->folderOutput)))
            return;
        bool accepted = false;
        const QString name = QInputDialog::getText(this, QStringLiteral("Save preset"), QStringLiteral("Preset name:"),
                                                   QLineEdit::Normal, selected->label, &accepted).trimmed();
        if (!accepted || name.isEmpty())
            return;
        if (name.size() > 100) {
            QMessageBox::warning(this, QStringLiteral("Save preset"), QStringLiteral("Use a name of 100 characters or fewer."));
            return;
        }
        const auto saved = readPresets();
        QString key = QUuid::createUuid().toString(QUuid::WithoutBraces);
        for (const auto &preset : saved) {
            if (preset.name.compare(name, Qt::CaseInsensitive) == 0) {
                if (QMessageBox::question(this, QStringLiteral("Replace preset?"),
                                          QStringLiteral("A preset with this name already exists. Replace it?"),
                                          QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                    return;
                key = preset.key;
                break;
            }
        }
        const Options options = currentOptions();
        QSettings settings;
        settings.beginGroup(QStringLiteral("UserPresets"));
        settings.beginGroup(key);
        settings.setValue(QStringLiteral("name"), name);
        settings.setValue(QStringLiteral("format"), selected->id);
        settings.setValue(QStringLiteral("quality"), options.quality);
        settings.setValue(QStringLiteral("width"), options.width);
        settings.setValue(QStringLiteral("height"), options.height);
        settings.setValue(QStringLiteral("keepMetadata"), options.keepMetadata);
        settings.setValue(QStringLiteral("bitrateKbps"), options.bitrateKbps);
        settings.setValue(QStringLiteral("codec"), options.codec);
        settings.setValue(QStringLiteral("hardwareAcceleration"), options.hardwareAcceleration);
        settings.setValue(QStringLiteral("targetBytes"), options.targetBytes);
        settings.setValue(QStringLiteral("allowDownscale"), options.allowDownscale);
        settings.setValue(QStringLiteral("speedPreset"), options.speedPreset);
        settings.endGroup();
        settings.endGroup();
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            QMessageBox::warning(this, QStringLiteral("Save preset"), QStringLiteral("Could not save your preset."));
            return;
        }
        loadPresets(key);
        setPresetMessage(QStringLiteral("Preset saved."));
    }

    void refreshQuickDefaults()
    {
        const auto *selected = currentFormat();
        bool enabled = false;
        if (selected) {
            QSettings settings;
            settings.beginGroup(QStringLiteral("QuickDefaults"));
            settings.beginGroup(selected->id);
            enabled = settings.value(QStringLiteral("enabled"), false).toBool();
        }
        quickStatus_->setText(limitSize_->isChecked()
            ? QStringLiteral("Separate from size presets")
            : enabled ? QStringLiteral("Saved defaults") : QStringLiteral("Standard defaults"));
        quickStatus_->setToolTip(enabled
            ? QStringLiteral("Quick actions for this format use your saved options and always save next to each original file.")
            : QStringLiteral("Quick actions use the standard conversion options and save next to each original file."));
        const bool capped = limitSize_->isChecked();
        saveQuick_->setEnabled(!queue_.isRunning() && selected && selected->available && !capped);
        saveQuick_->setToolTip(capped
            ? QStringLiteral("Turn off the size limit to save ordinary quick action defaults. Use a named preset to save a custom size limit.")
            : QStringLiteral("Use these ordinary format options for quick actions. Results are saved beside the source files."));
        resetQuick_->setEnabled(!queue_.isRunning() && selected && enabled);
    }

    void saveQuickDefaults()
    {
        const auto *selected = currentFormat();
        if (!selected || !selected->available || queue_.isRunning() || limitSize_->isChecked())
            return;
        const auto options = currentOptions();
        QSettings settings;
        settings.beginGroup(QStringLiteral("QuickDefaults"));
        settings.beginGroup(selected->id);
        settings.setValue(QStringLiteral("quality"), options.quality);
        settings.setValue(QStringLiteral("width"), options.width);
        settings.setValue(QStringLiteral("height"), options.height);
        settings.setValue(QStringLiteral("keepMetadata"), options.keepMetadata);
        settings.setValue(QStringLiteral("bitrateKbps"), options.bitrateKbps);
        settings.setValue(QStringLiteral("codec"), options.codec);
        settings.setValue(QStringLiteral("hardwareAcceleration"), options.hardwareAcceleration);
        settings.setValue(QStringLiteral("speedPreset"), options.speedPreset);
        settings.remove(QStringLiteral("targetBytes"));
        settings.remove(QStringLiteral("allowDownscale"));
        settings.setValue(QStringLiteral("enabled"), true);
        settings.endGroup();
        settings.endGroup();
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            QMessageBox::warning(this, QStringLiteral("Quick defaults"), QStringLiteral("Could not save your quick conversion defaults."));
            return;
        }
        refreshQuickDefaults();
    }

    void resetQuickDefaults()
    {
        const auto *selected = currentFormat();
        if (!selected || queue_.isRunning())
            return;
        QSettings settings;
        settings.beginGroup(QStringLiteral("QuickDefaults"));
        settings.remove(selected->id);
        settings.endGroup();
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            QMessageBox::warning(this, QStringLiteral("Quick defaults"), QStringLiteral("Could not reset your quick conversion defaults."));
            return;
        }
        refreshQuickDefaults();
    }

    void removeCurrentPreset()
    {
        const QString key = presets_->currentData().toString();
        if (key.isEmpty())
            return;
        if (QMessageBox::question(this, QStringLiteral("Remove preset?"),
                                  QStringLiteral("Remove the selected saved preset? This will not affect any files."),
                                  QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        QSettings settings;
        settings.beginGroup(QStringLiteral("UserPresets"));
        settings.remove(key);
        settings.endGroup();
        settings.sync();
        if (settings.status() != QSettings::NoError) {
            QMessageBox::warning(this, QStringLiteral("Remove preset"), QStringLiteral("Could not remove your preset."));
            return;
        }
        loadPresets();
        setPresetMessage(QStringLiteral("Preset removed."));
    }

    QString requestedPreset_;
    bool targetSizeOnly_ = false;
    QString targetCategory_;
    qint64 targetBytes_ = 100000;
    QString lastOutput_;
    QList<Format> formats_;
    ConversionQueue queue_;
    bool cancelling_ = false;
    bool closeAfterFinish_ = false;

    QGroupBox *batchPanel_ = nullptr;
    QWidget *settingsPanel_ = nullptr;
    QTreeWidget *files_ = nullptr;
    QPushButton *add_ = nullptr;
    QPushButton *remove_ = nullptr;
    QLabel *fileCount_ = nullptr;

    QFormLayout *form_ = nullptr;
    QComboBox *format_ = nullptr;
    QLabel *formatMessage_ = nullptr;
    QWidget *presetField_ = nullptr;
    QWidget *quickField_ = nullptr;
    QComboBox *presets_ = nullptr;
    QPushButton *savePreset_ = nullptr;
    QPushButton *removePreset_ = nullptr;
    QLabel *presetMessage_ = nullptr;
    QLabel *quickStatus_ = nullptr;
    QPushButton *saveQuick_ = nullptr;
    QPushButton *resetQuick_ = nullptr;
    QCheckBox *limitSize_ = nullptr;
    QWidget *targetRow_ = nullptr;
    QDoubleSpinBox *targetValue_ = nullptr;
    QComboBox *targetUnit_ = nullptr;
    QCheckBox *allowDownscale_ = nullptr;
    QLabel *targetHint_ = nullptr;

    QSpinBox *quality_ = nullptr;
    QWidget *resize_ = nullptr;
    QSpinBox *width_ = nullptr;
    QSpinBox *height_ = nullptr;
    QCheckBox *metadata_ = nullptr;
    QSpinBox *bitrate_ = nullptr;
    QComboBox *codec_ = nullptr;
    QCheckBox *acceleration_ = nullptr;
    QComboBox *speed_ = nullptr;
    QGroupBox *destinationGroup_ = nullptr;

    QRadioButton *beside_ = nullptr;
    QRadioButton *custom_ = nullptr;
    QLineEdit *destination_ = nullptr;
    QPushButton *browse_ = nullptr;
    QLabel *destinationMessage_ = nullptr;

    QLabel *status_ = nullptr;
    QProgressBar *progress_ = nullptr;
    QProgressBar *active_ = nullptr;
    QToolButton *details_ = nullptr;
    QPlainTextEdit *log_ = nullptr;

    QPushButton *openOutput_ = nullptr;
    QPushButton *close_ = nullptr;
    QPushButton *cancel_ = nullptr;
    QPushButton *convert_ = nullptr;
};

} // namespace

int runDialog(const QStringList &sources, const QString &presetId, bool targetSizeOnly)
{
    ConvertDialog dialog(sources, presetId, targetSizeOnly);
    dialog.exec();
    return 0;
}

} // namespace kconvert

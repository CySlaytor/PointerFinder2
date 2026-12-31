#include "StructureHierarchyWidget.h"

#include "Models/GlobalSettings.h"
#include "UI/Common/ThemeManager.h"

#include <QApplication>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QStyledItemDelegate>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace PointerFinder2::UI {

using namespace PointerFinder2::Core;
using namespace PointerFinder2::DataModels;

namespace {
// Item delegate restricting cell editing strictly to Column 0 (Description / Name)
// and rendering a non-destructive "[Tmpl]" badge on template-inherited array entries.
class NonEditableColumnDelegate : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        if (index.column() != 0) {
            return nullptr;
        }
        return QStyledItemDelegate::createEditor(parent, option, index);
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyleOptionViewItem opt(option);
        initStyleOption(&opt, index);
        if (index.column() == 0 && index.data(StructureHierarchyWidget::ROLE_IS_TEMPLATE_INHERITED).toBool()) {
            opt.text = opt.text + " [Tmpl]";
        }
        QStyledItemDelegate::paint(painter, opt, index);
    }
};

inline void parseSizeAndDescription(const QString& rawDesc, QString& outSize, QString& outCleanDesc) {
    CodeNoteHierarchyEngine::parseSizeAndDescription(rawDesc, outSize, outCleanDesc);
}

inline uint32_t extractMaskValueFromText(const QString& text) {
    return CodeNoteHierarchyEngine::extractMaskValueFromText(text);
}

inline bool parseArrayDimensionsFromText(const QString& text, uint32_t& outTotalBytes, uint32_t& outStride) {
    return CodeNoteHierarchyEngine::parseArrayDimensionsFromText(text, outTotalBytes, outStride);
}

inline uint32_t resolveVarSizeFromTag(const QString& sizeTag) {
    return CodeNoteHierarchyEngine::resolveVarSizeFromTag(sizeTag);
}

int32_t getNodeOffsetValue(QTreeWidgetItem* item) {
    if (!item)
        return 0;
    return item->data(2, Qt::UserRole).isValid() ? item->data(2, Qt::UserRole).toInt() : item->data(1, Qt::UserRole).toInt();
}

// Standard RetroAchievements memory data types (>= 8-bit allocation sizes)
static const QStringList StandardRATypes = {
    "8-bit",      "16-bit",     "24-bit",     "32-bit",
    "16-bit BE",  "24-bit BE",  "32-bit BE",  "Float",
    "Float BE",   "Double32",   "Double32 BE","MBF32",
    "MBF32 LE"
};

static const QStringList BitfieldRATypes = {
    "Bit0", "Bit1", "Bit2", "Bit3", "Bit4", "Bit5", "Bit6", "Bit7", "Lower4", "Upper4", "BitCount"
};

// Compact modal dialog for editing one or more node offsets with persisted window position.
class EditOffsetDialog : public QDialog {
  public:
    EditOffsetDialog(int itemCount, const QString& initialHex, QWidget* parent = nullptr) : QDialog(parent) {
        setWindowTitle(itemCount > 1 ? QString("Edit Offset (Hex) - %1 items").arg(itemCount) : QString("Edit Offset (Hex)"));
        setModal(true);
        setFixedWidth(300);
        setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(12, 10, 12, 10);
        layout->setSpacing(8);
        layout->setSizeConstraint(QLayout::SetFixedSize);

        QString prompt = (itemCount > 1)
                             ? QString("Apply offset to %1 selected entries (Hex, e.g. 0x14):").arg(itemCount)
                             : QString("Offset (Hex, e.g. 0x14, 0x08):");
        layout->addWidget(new QLabel(prompt, this));

        m_offsetEdit = new QLineEdit(initialHex, this);
        m_offsetEdit->setFont(QFont("Consolas", 10));
        m_offsetEdit->setValidator(
            new QRegularExpressionValidator(QRegularExpression(R"(^[\+\-]?(?:0[xX])?[0-9a-fA-F]*$)"), m_offsetEdit));
        layout->addWidget(m_offsetEdit);

        auto* btnLayout = new QHBoxLayout();
        btnLayout->setSpacing(6);
        auto* okBtn = new QPushButton("OK", this);
        okBtn->setObjectName("okButton");
        okBtn->setDefault(true);
        auto* cancelBtn = new QPushButton("Cancel", this);
        cancelBtn->setObjectName("cancelButton");
        btnLayout->addStretch();
        btnLayout->addWidget(okBtn);
        btnLayout->addWidget(cancelBtn);
        layout->addLayout(btnLayout);

        connect(okBtn, &QPushButton::clicked, this, &QDialog::accept);
        connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
        connect(m_offsetEdit, &QLineEdit::returnPressed, this, &QDialog::accept);

        loadPositionSettings();
        m_offsetEdit->setFocus();
        m_offsetEdit->selectAll();
    }

    QString getOffsetText() const { return m_offsetEdit ? m_offsetEdit->text().trimmed() : QString(); }

  protected:
    void done(int r) override {
        savePositionSettings();
        QDialog::done(r);
    }

  private:
    QLineEdit* m_offsetEdit = nullptr;

    void loadPositionSettings() {
        QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
        QSettings settings(iniPath, QSettings::IniFormat);
        settings.beginGroup("DialogPositions");
        if (settings.contains("EditOffsetDialog")) {
            QString val = settings.value("EditOffsetDialog").toString();
            if (!val.startsWith("@ByteArray")) {
                QStringList parts = val.split(',');
                if (parts.size() >= 2) {
                    bool okX = false, okY = false;
                    int x = parts[0].trimmed().toInt(&okX);
                    int y = parts[1].trimmed().toInt(&okY);
                    if (okX && okY) {
                        QPoint targetPos(x, y);
                        QRect targetRect(targetPos, sizeHint());
                        bool onScreen = false;
                        for (QScreen* screen : QGuiApplication::screens()) {
                            if (screen != nullptr && screen->availableGeometry().intersects(targetRect)) {
                                onScreen = true;
                                break;
                            }
                        }
                        if (!onScreen && QGuiApplication::primaryScreen() != nullptr) {
                            QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
                            int maxX = std::max(avail.left(), avail.right() - targetRect.width());
                            int maxY = std::max(avail.top(), avail.bottom() - targetRect.height());
                            targetPos = QPoint(std::clamp(targetPos.x(), avail.left(), maxX),
                                               std::clamp(targetPos.y(), avail.top(), maxY));
                        }
                        move(targetPos);
                    }
                }
            }
        }
        settings.endGroup();
    }

    void savePositionSettings() {
        QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
        QSettings settings(iniPath, QSettings::IniFormat);
        settings.beginGroup("DialogPositions");
        settings.setValue("EditOffsetDialog", QString("%1, %2").arg(pos().x()).arg(pos().y()));
        settings.endGroup();
    }
};
} // namespace

StructureHierarchyWidget::StructureHierarchyWidget(QWidget* parent) : QWidget(parent) { setupLayout(); }

StructureHierarchyWidget::~StructureHierarchyWidget() {
    saveColumnSettings();
}

QIcon StructureHierarchyWidget::getThemeIcon(const QString& resourcePath) const {
    return ThemeManager::getIcon(resourcePath, GlobalSettings::activeTheme);
}

void StructureHierarchyWidget::updateThemeIcons() {
    m_addVariableBtn->setIcon(getThemeIcon(":/icons/bookmark_add.svg"));
    m_addPointerBtn->setIcon(getThemeIcon(":/icons/attach.svg"));
    if (m_descriptionsBtn) {
        m_descriptionsBtn->setIcon(getThemeIcon(":/icons/copy_note.svg"));
    }
    m_followPointerBtn->setIcon(getThemeIcon(":/icons/follow_pointer.svg"));
    m_removeNodeBtn->setIcon(getThemeIcon(":/icons/delete.svg"));
    m_toggleMetadataBtn->setIcon(getThemeIcon(":/icons/converter.svg"));

    m_treeCopyRaAction->setIcon(getThemeIcon(":/icons/copy_ra.svg"));
    m_treeCopyNoteAction->setIcon(getThemeIcon(":/icons/copy_note.svg"));
    m_treeCopyAddressAction->setIcon(getThemeIcon(":/icons/copy.svg"));
    m_treeCopyValueAction->setIcon(getThemeIcon(":/icons/copy_ra.svg"));
}

void StructureHierarchyWidget::setEmulatorManager(Emulators::IEmulatorManager* manager) { m_manager = manager; }

QTreeWidgetItem* StructureHierarchyWidget::currentItem() const { return m_structureTree ? m_structureTree->currentItem() : nullptr; }

QList<QTreeWidgetItem*> StructureHierarchyWidget::selectedItemsInOrder() const {
    QList<QTreeWidgetItem*> result;
    if (!m_structureTree)
        return result;

    QList<QTreeWidgetItem*> selected = m_structureTree->selectedItems();
    if (selected.isEmpty())
        return result;

    // Collect selected items in natural top-to-bottom visual hierarchy order
    QTreeWidgetItemIterator it(m_structureTree);
    while (*it) {
        if (selected.contains(*it)) {
            result.append(*it);
        }
        ++it;
    }
    return result;
}

QTreeWidget* StructureHierarchyWidget::treeWidget() const { return m_structureTree; }

void StructureHierarchyWidget::clearTree() {
    m_dynamicProjection = DynamicArrayProjection{};
    if (m_structureTree) {
        m_structureTree->blockSignals(true);
        m_structureTree->clear();
        m_structureTree->blockSignals(false);
    }
    if (m_metadataTree) {
        m_metadataTree->blockSignals(true);
        m_metadataTree->clear();
        m_metadataTree->blockSignals(false);
    }
}

QTreeWidgetItem* StructureHierarchyWidget::getTwinItem(QTreeWidgetItem* item) const {
    if (!item)
        return nullptr;
    return static_cast<QTreeWidgetItem*>(item->data(0, ROLE_TWIN_ITEM).value<void*>());
}

void StructureHierarchyWidget::setTwinItems(QTreeWidgetItem* leftItem, QTreeWidgetItem* rightItem) {
    if (!leftItem || !rightItem)
        return;
    leftItem->setData(0, ROLE_TWIN_ITEM, QVariant::fromValue(static_cast<void*>(rightItem)));
    rightItem->setData(0, ROLE_TWIN_ITEM, QVariant::fromValue(static_cast<void*>(leftItem)));
}

bool StructureHierarchyWidget::parseArrayDimensions(QTreeWidgetItem* item, uint32_t& outTotalBytes, uint32_t& outStride) const {
    outTotalBytes = 0;
    outStride = 0;
    if (!item)
        return false;

    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    QTreeWidgetItem* meta = hierItem ? getTwinItem(hierItem) : item;
    if (!hierItem)
        return false;

    QString desc = hierItem->text(0).trimmed();
    QString sizeText = meta ? meta->text(META_COL_SIZE).trimmed() : "";

    if (parseArrayDimensionsFromText(desc, outTotalBytes, outStride) ||
        parseArrayDimensionsFromText(sizeText, outTotalBytes, outStride)) {
        return true;
    }

    uint32_t storedSize = hierItem->data(0, Qt::UserRole + 5).toUInt();
    if (hierItem->data(0, Qt::UserRole + 6).toBool() && storedSize > 0) {
        outTotalBytes = storedSize;
        outStride = 0;
        return true;
    }
    return false;
}

bool StructureHierarchyWidget::isArrayItem(QTreeWidgetItem* item) const {
    uint32_t totalBytes = 0;
    uint32_t stride = 0;
    return parseArrayDimensions(item, totalBytes, stride);
}

bool StructureHierarchyWidget::isInlineArrayItem(QTreeWidgetItem* item) const {
    if (!item)
        return false;
    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    QTreeWidgetItem* meta = hierItem ? getTwinItem(hierItem) : item;
    if (!hierItem || !isArrayItem(hierItem))
        return false;

    QString sizeText = meta ? meta->text(META_COL_SIZE) : "";
    bool explicitlyPointer = hierItem->text(0).contains("Pointer", Qt::CaseInsensitive) ||
                             sizeText.contains("Pointer", Qt::CaseInsensitive) || sizeText.contains("&");
    return !explicitlyPointer;
}

bool StructureHierarchyWidget::isTemplateInheritedItem(QTreeWidgetItem* item) const {
    if (!item)
        return false;
    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    return hierItem && hierItem->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool();
}

QTreeWidgetItem* StructureHierarchyWidget::getTemplateSourceItem(QTreeWidgetItem* item) const {
    if (!item)
        return nullptr;
    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (!hierItem)
        return nullptr;
    return static_cast<QTreeWidgetItem*>(hierItem->data(0, ROLE_TEMPLATE_SOURCE_ITEM).value<void*>());
}

QTreeWidgetItem* StructureHierarchyWidget::getConsumedTemplateItem(QTreeWidgetItem* item) const {
    if (!item)
        return nullptr;
    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (!hierItem)
        return nullptr;
    return static_cast<QTreeWidgetItem*>(hierItem->data(0, ROLE_CONSUMED_TEMPLATE_ITEM).value<void*>());
}

bool StructureHierarchyWidget::isPointerItem(QTreeWidgetItem* item) const {
    if (!item)
        return false;
    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (!hierItem)
        return false;
    if (isInlineArrayItem(hierItem)) {
        return false;
    }
    QTreeWidgetItem* meta = getTwinItem(hierItem);
    QString sizeText = meta ? meta->text(META_COL_SIZE).trimmed() : "";

    if (hierItem->childCount() > 0) {
        return true;
    }
    if (sizeText.contains("Pointer", Qt::CaseInsensitive) || sizeText.contains("&")) {
        return true;
    }
    if (!sizeText.isEmpty()) {
        QString lowerSize = sizeText.toLower();
        bool canBePointerSize = lowerSize.startsWith("32-bit") || lowerSize == "32bit" ||
                                lowerSize.startsWith("24-bit") || lowerSize == "24bit";
        if (!canBePointerSize) {
            return false;
        }
    }
    return hierItem->text(0).contains("Pointer", Qt::CaseInsensitive);
}

int StructureHierarchyWidget::getColumnMinWidth(int column) const {
    switch (column) {
    case COL_NAME:
        return 120;
    case COL_SIZE:
        return 65;
    case COL_OFFSET:
        return 55;
    case COL_RESOLVED:
    case COL_VALUE:
        return 88; // Sufficient for full 8-digit hexadecimal addresses (e.g. 0x80B4A600)
    default:
        return 50;
    }
}

void StructureHierarchyWidget::setMetadataVisible(bool visible) {
    if (!m_metadataTree || !m_innerSplitter)
        return;

    m_toggleMetadataBtn->blockSignals(true);
    m_toggleMetadataBtn->setChecked(visible);
    m_toggleMetadataBtn->blockSignals(false);

    QList<int> sizes = m_innerSplitter->sizes();
    if (visible) {
        // Position vertical scrollbar strictly on the far right of the metadata grid
        m_structureTree->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        m_metadataTree->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);

        int restoreW = (m_lastMetadataWidth >= 200) ? m_lastMetadataWidth : 320;
        m_metadataTree->setVisible(true);
        if (sizes.size() >= 2) {
            sizes[1] = restoreW;
            sizes[0] = std::max(120, m_innerSplitter->width() - restoreW - m_innerSplitter->handleWidth());
            m_innerSplitter->setSizes(sizes);
        }
    } else {
        // Position vertical scrollbar on the far right of the full-width structure tree
        m_structureTree->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        m_metadataTree->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

        if (sizes.size() >= 2 && sizes[1] > 0) {
            m_lastMetadataWidth = sizes[1];
        }
        m_metadataTree->setVisible(false);
        if (sizes.size() >= 2) {
            sizes[0] = m_innerSplitter->width();
            sizes[1] = 0;
            m_innerSplitter->setSizes(sizes);
        }
    }
    saveColumnSettings();
}

bool StructureHierarchyWidget::isMetadataVisible() const {
    return m_metadataTree && m_metadataTree->isVisible();
}

QString StructureHierarchyWidget::getNodeSizeTag(QTreeWidgetItem* item) const {
    if (!item)
        return QString();
    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    QTreeWidgetItem* meta = hierItem ? getTwinItem(hierItem) : item;
    return meta ? meta->text(META_COL_SIZE).trimmed() : QString();
}

void StructureHierarchyWidget::onToggleMetadataClicked() {
    setMetadataVisible(m_toggleMetadataBtn->isChecked());
}

void StructureHierarchyWidget::saveColumnSettings() {
    if (m_isLoadingSettings || !m_metadataTree)
        return;

    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DissectStructure");
    settings.setValue("colWidthName", m_structureTree ? m_structureTree->columnWidth(0) : 386);
    settings.setValue("colWidthSize", m_metadataTree->columnWidth(META_COL_SIZE));
    settings.setValue("colWidthOffset", m_metadataTree->columnWidth(META_COL_OFFSET));
    settings.setValue("colWidthResolved", m_metadataTree->columnWidth(META_COL_RESOLVED));
    settings.setValue("colWidthPointerVal", m_metadataTree->columnWidth(META_COL_VALUE));
    settings.setValue("metadataColumnsVisible", isMetadataVisible());
    settings.setValue("lastMetadataWidth", m_lastMetadataWidth);

    // Save human-readable integer splitter sizes rather than binary byte arrays
    if (m_innerSplitter) {
        QList<int> splitterSizes = m_innerSplitter->sizes();
        int splitLeft = (splitterSizes.size() >= 1) ? splitterSizes[0] : 0;
        int splitRight = (splitterSizes.size() >= 2 && splitterSizes[1] > 0) ? splitterSizes[1] : m_lastMetadataWidth;
        if (splitLeft > 0) {
            settings.setValue("hierarchySplitterLeft", splitLeft);
        }
        if (splitRight > 0) {
            settings.setValue("hierarchySplitterRight", splitRight);
        }
    }
    settings.endGroup();
}

void StructureHierarchyWidget::loadColumnSettings() {
    if (!m_metadataTree)
        return;

    m_isLoadingSettings = true;

    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DissectStructure");

    // Default to preferred proportions when settings.ini does not exist
    int wName = settings.value("colWidthName", 386).toInt();
    int wSize = settings.value("colWidthSize", 77).toInt();
    int wOffset = settings.value("colWidthOffset", 65).toInt();
    int wResolved = settings.value("colWidthResolved", 88).toInt();
    int wValue = settings.value("colWidthPointerVal", 90).toInt();
    bool metaVisible = settings.value("metadataColumnsVisible", true).toBool();
    m_lastMetadataWidth = settings.value("lastMetadataWidth", 320).toInt();

    int splitLeft = settings.value("hierarchySplitterLeft", 386).toInt();
    int splitRight = settings.value("hierarchySplitterRight", 320).toInt();
    if (splitRight >= 200) {
        m_lastMetadataWidth = splitRight;
    }

    if (m_innerSplitter) {
        if (metaVisible) {
            m_innerSplitter->setSizes({splitLeft, splitRight});
        } else {
            m_innerSplitter->setSizes({splitLeft + splitRight, 0});
        }
    }
    settings.endGroup();

    m_isAdjustingColumns = true;
    if (m_structureTree) {
        m_structureTree->setColumnWidth(0, std::max(getColumnMinWidth(COL_NAME), wName));
    }
    m_metadataTree->setColumnWidth(META_COL_SIZE, std::max(getColumnMinWidth(COL_SIZE), wSize));
    m_metadataTree->setColumnWidth(META_COL_OFFSET, std::max(getColumnMinWidth(COL_OFFSET), wOffset));
    m_metadataTree->setColumnWidth(META_COL_RESOLVED, std::max(getColumnMinWidth(COL_RESOLVED), wResolved));
    m_metadataTree->setColumnWidth(META_COL_VALUE, std::max(getColumnMinWidth(COL_VALUE), wValue));
    m_isAdjustingColumns = false;

    setMetadataVisible(metaVisible);
    m_isLoadingSettings = false;
}

void StructureHierarchyWidget::adjustColumnWidths() {
    if (m_isAdjustingColumns || !m_structureTree || !m_metadataTree)
        return;

    m_isAdjustingColumns = true;
    int w1 = std::max(getColumnMinWidth(COL_SIZE), m_metadataTree->columnWidth(META_COL_SIZE));
    int w2 = std::max(getColumnMinWidth(COL_OFFSET), m_metadataTree->columnWidth(META_COL_OFFSET));
    int w3 = std::max(getColumnMinWidth(COL_RESOLVED), m_metadataTree->columnWidth(META_COL_RESOLVED));
    int w4 = std::max(getColumnMinWidth(COL_VALUE), m_metadataTree->columnWidth(META_COL_VALUE));

    m_metadataTree->setColumnWidth(META_COL_SIZE, w1);
    m_metadataTree->setColumnWidth(META_COL_OFFSET, w2);
    m_metadataTree->setColumnWidth(META_COL_RESOLVED, w3);
    m_metadataTree->setColumnWidth(META_COL_VALUE, w4);
    m_isAdjustingColumns = false;
}

void StructureHierarchyWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    adjustColumnWidths();
}

void StructureHierarchyWidget::setupLayout() {
    setMinimumWidth(280);

    auto* leftLayout = new QVBoxLayout(this);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(6);

    // Integrated Dual-Synchronized Splitter inside Structure Hierarchy Widget
    m_innerSplitter = new QSplitter(Qt::Horizontal, this);
    m_innerSplitter->setChildrenCollapsible(false);

    // 1. Left Hierarchy Tree: Houses Description / Name without scrollbar clutter
    m_structureTree = new QTreeWidget(m_innerSplitter);
    m_structureTree->setColumnCount(1);
    m_structureTree->setHeaderLabels({"Description / Name"});
    m_structureTree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_structureTree->header()->setSectionResizeMode(0, QHeaderView::Interactive);
    m_structureTree->header()->setStretchLastSection(true);
    m_structureTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_structureTree->setAlternatingRowColors(true);
    m_structureTree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_structureTree->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
    m_structureTree->setExpandsOnDoubleClick(false);
    m_structureTree->setItemDelegate(new NonEditableColumnDelegate(m_structureTree));
    m_structureTree->setUniformRowHeights(true);

    // 2. Right Metadata Grid: Houses pinned Size, Offset, Resolved RAM, and Pointer Val with horizontal scrollbar
    m_metadataTree = new QTreeWidget(m_innerSplitter);
    m_metadataTree->setColumnCount(4);
    m_metadataTree->setHeaderLabels({"Size", "Offset", "Resolved RAM", "Pointer Val"});
    m_metadataTree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_metadataTree->setRootIsDecorated(false);
    m_metadataTree->setIndentation(0);
    m_metadataTree->header()->setStretchLastSection(false);
    m_metadataTree->header()->setMinimumSectionSize(50);
    m_metadataTree->header()->setSectionResizeMode(META_COL_SIZE, QHeaderView::Interactive);
    m_metadataTree->header()->setSectionResizeMode(META_COL_OFFSET, QHeaderView::Interactive);
    m_metadataTree->header()->setSectionResizeMode(META_COL_RESOLVED, QHeaderView::Interactive);
    m_metadataTree->header()->setSectionResizeMode(META_COL_VALUE, QHeaderView::Interactive);
    m_metadataTree->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_metadataTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_metadataTree->setAlternatingRowColors(true);
    m_metadataTree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_metadataTree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_metadataTree->setUniformRowHeights(true);

    m_innerSplitter->addWidget(m_structureTree);
    m_innerSplitter->addWidget(m_metadataTree);
    m_innerSplitter->setStretchFactor(0, 1);
    m_innerSplitter->setStretchFactor(1, 0);

    leftLayout->addWidget(m_innerSplitter, 1);

    // Lockstep Vertical Scrolling Synchronization
    connect(m_structureTree->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (m_isSyncingScroll)
            return;
        m_isSyncingScroll = true;
        m_metadataTree->verticalScrollBar()->setValue(value);
        m_isSyncingScroll = false;
    });
    connect(m_metadataTree->verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (m_isSyncingScroll)
            return;
        m_isSyncingScroll = true;
        m_structureTree->verticalScrollBar()->setValue(value);
        m_isSyncingScroll = false;
    });

    // Lockstep Expansion & Collapse Synchronization
    connect(m_structureTree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (m_isSyncingExpand)
            return;
        m_isSyncingExpand = true;
        if (auto* twin = getTwinItem(item)) {
            twin->setExpanded(true);
        }
        m_isSyncingExpand = false;
    });
    connect(m_structureTree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem* item) {
        if (m_isSyncingExpand)
            return;
        m_isSyncingExpand = true;
        if (auto* twin = getTwinItem(item)) {
            twin->setExpanded(false);
        }
        m_isSyncingExpand = false;
    });

    // Lockstep Multi-Selection Synchronization
    connect(m_structureTree, &QTreeWidget::itemSelectionChanged, this, [this]() {
        if (m_isSyncingSelection)
            return;
        m_isSyncingSelection = true;
        m_metadataTree->blockSignals(true);
        m_metadataTree->clearSelection();
        for (auto* item : m_structureTree->selectedItems()) {
            if (auto* twin = getTwinItem(item)) {
                twin->setSelected(true);
            }
        }
        if (auto* curLeft = m_structureTree->currentItem()) {
            if (auto* curTwin = getTwinItem(curLeft)) {
                m_metadataTree->setCurrentItem(curTwin, 0, QItemSelectionModel::NoUpdate);
            }
        }
        m_metadataTree->blockSignals(false);
        m_isSyncingSelection = false;
        emit treeSelectionChanged();
    });
    connect(m_metadataTree, &QTreeWidget::itemSelectionChanged, this, [this]() {
        if (m_isSyncingSelection)
            return;
        m_isSyncingSelection = true;
        m_structureTree->blockSignals(true);
        m_structureTree->clearSelection();
        for (auto* item : m_metadataTree->selectedItems()) {
            if (auto* twin = getTwinItem(item)) {
                twin->setSelected(true);
            }
        }
        if (auto* curMeta = m_metadataTree->currentItem()) {
            if (auto* curTwin = getTwinItem(curMeta)) {
                m_structureTree->setCurrentItem(curTwin, 0, QItemSelectionModel::NoUpdate);
            }
        }
        m_structureTree->blockSignals(false);
        m_isSyncingSelection = false;
        emit treeSelectionChanged();
    });

    connect(m_structureTree->header(), &QHeaderView::sectionResized, this, [this](int, int, int) {
        if (!m_isAdjustingColumns) {
            saveColumnSettings();
        }
    });

    // Enforce individual column minimum widths during manual resize and auto-save adjustments
    connect(m_metadataTree->header(), &QHeaderView::sectionResized, this,
            [this](int logicalIndex, int /*oldSize*/, int newSize) {
                if (m_isAdjustingColumns)
                    return;

                int minWidth = getColumnMinWidth(logicalIndex + 1);
                if (newSize < minWidth) {
                    m_isAdjustingColumns = true;
                    m_metadataTree->setColumnWidth(logicalIndex, minWidth);
                    m_isAdjustingColumns = false;
                }

                saveColumnSettings();
            });

    connect(m_innerSplitter, &QSplitter::splitterMoved, this, [this]() { saveColumnSettings(); });

    // Install event filter on m_structureTree to handle navigation and hierarchy shortcuts (Enter, F, V, P, Delete, X)
    m_structureTree->installEventFilter(this);
    m_metadataTree->installEventFilter(this);

    // Setup actions and keyboard shortcuts for Structure Hierarchy
    m_treeCopyRaAction = new QAction(getThemeIcon(":/icons/copy_ra.svg"), "Copy as RetroAchievements Format", this);
    m_treeCopyRaAction->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    m_treeCopyRaAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_treeCopyRaAction, &QAction::triggered, this, &StructureHierarchyWidget::copyRaRequested);

    m_treeCopyNoteAction = new QAction(getThemeIcon(":/icons/copy_note.svg"), "Copy Code Note", this);
    connect(m_treeCopyNoteAction, &QAction::triggered, this, &StructureHierarchyWidget::copyNoteRequested);

    m_treeCopyAddressAction = new QAction(getThemeIcon(":/icons/copy.svg"), "Copy Address", this);
    m_treeCopyAddressAction->setShortcut(QKeySequence::Copy);
    m_treeCopyAddressAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_treeCopyAddressAction, &QAction::triggered, this, &StructureHierarchyWidget::copyAddressRequested);

    m_treeCopyValueAction = new QAction(getThemeIcon(":/icons/copy_ra.svg"), "Copy Value", this);
    m_treeCopyValueAction->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));
    m_treeCopyValueAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(m_treeCopyValueAction, &QAction::triggered, this, &StructureHierarchyWidget::copyValueRequested);

    m_structureTree->addAction(m_treeCopyRaAction);
    m_structureTree->addAction(m_treeCopyNoteAction);
    m_structureTree->addAction(m_treeCopyAddressAction);
    m_structureTree->addAction(m_treeCopyValueAction);

    m_metadataTree->addAction(m_treeCopyRaAction);
    m_metadataTree->addAction(m_treeCopyNoteAction);
    m_metadataTree->addAction(m_treeCopyAddressAction);
    m_metadataTree->addAction(m_treeCopyValueAction);

    // Hook Delete key to remove selected hierarchy node(s)
    auto* removeKeyAction = new QAction(this);
    removeKeyAction->setShortcut(QKeySequence::Delete);
    removeKeyAction->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    connect(removeKeyAction, &QAction::triggered, this, &StructureHierarchyWidget::removeNodeClicked);
    m_structureTree->addAction(removeKeyAction);
    m_metadataTree->addAction(removeKeyAction);

    m_offsetPreviewLabel = new QLabel("Select an address in Memory Viewer to calculate relative offset.", this);
    m_offsetPreviewLabel->setObjectName("offsetPreviewLabel");
    leftLayout->addWidget(m_offsetPreviewLabel);

    auto* treeButtonsRow = new QHBoxLayout();
    treeButtonsRow->setSpacing(6);

    m_addVariableBtn = new QPushButton("Add Variable", this);
    m_addVariableBtn->setToolTip("Add variable at selected address (Shortcut: V)");
    m_addVariableBtn->setIcon(getThemeIcon(":/icons/bookmark_add.svg"));
    m_addVariableBtn->setFixedHeight(26);
    m_addVariableBtn->setAutoDefault(false);
    m_addVariableBtn->setDefault(false);

    m_addPointerBtn = new QPushButton("Add Pointer", this);
    m_addPointerBtn->setToolTip("Add pointer at selected address (Shortcut: P)");
    m_addPointerBtn->setIcon(getThemeIcon(":/icons/attach.svg"));
    m_addPointerBtn->setFixedHeight(26);
    m_addPointerBtn->setAutoDefault(false);
    m_addPointerBtn->setDefault(false);

    m_descriptionsBtn = new QPushButton("Descriptions", this);
    m_descriptionsBtn->setToolTip("Add or edit value descriptions for selected variable (Shortcut: D)");
    m_descriptionsBtn->setIcon(getThemeIcon(":/icons/copy_note.svg"));
    m_descriptionsBtn->setFixedHeight(26);
    m_descriptionsBtn->setAutoDefault(false);
    m_descriptionsBtn->setDefault(false);

    m_followPointerBtn = new QPushButton("Follow Pointer", this);
    m_followPointerBtn->setToolTip("Follow pointer value to destination address (Shortcut: Enter or F)");
    m_followPointerBtn->setIcon(getThemeIcon(":/icons/follow_pointer.svg"));
    m_followPointerBtn->setFixedHeight(26);
    m_followPointerBtn->setAutoDefault(false);
    m_followPointerBtn->setDefault(false);

    m_removeNodeBtn = new QPushButton("Remove", this);
    m_removeNodeBtn->setIcon(getThemeIcon(":/icons/delete.svg"));
    m_removeNodeBtn->setToolTip("Remove selected node (Shortcut: Delete / X)");
    m_removeNodeBtn->setFixedHeight(26);
    m_removeNodeBtn->setAutoDefault(false);
    m_removeNodeBtn->setDefault(false);

    m_toggleMetadataBtn = new QPushButton("Metadata", this);
    m_toggleMetadataBtn->setToolTip("Show/Hide Metadata Columns (Size, Offset, Resolved RAM, Pointer Val)");
    m_toggleMetadataBtn->setIcon(getThemeIcon(":/icons/converter.svg"));
    m_toggleMetadataBtn->setCheckable(true);
    m_toggleMetadataBtn->setChecked(true);
    m_toggleMetadataBtn->setFixedHeight(26);
    m_toggleMetadataBtn->setAutoDefault(false);
    m_toggleMetadataBtn->setDefault(false);

    m_hexModeCheck = new QCheckBox("Hex", this);
    m_hexModeCheck->setToolTip("Display Dissect Hierarchy variable values in hexadecimal (does not affect Memory Viewer).");
    m_hexModeCheck->setChecked(true);
    m_hexModeCheck->setFixedHeight(26);

    // Reordered exactly to: Add Variable | Add Pointer | Follow Pointer | Descriptions | Remove | Metadata | Hex
    treeButtonsRow->addWidget(m_addVariableBtn, 1);
    treeButtonsRow->addWidget(m_addPointerBtn, 1);
    treeButtonsRow->addWidget(m_followPointerBtn, 1);
    treeButtonsRow->addWidget(m_descriptionsBtn, 1);
    treeButtonsRow->addWidget(m_removeNodeBtn, 1);
    treeButtonsRow->addWidget(m_toggleMetadataBtn, 1);
    treeButtonsRow->addWidget(m_hexModeCheck);
    leftLayout->addLayout(treeButtonsRow);

    // Load persisted column widths and metadata visibility
    loadColumnSettings();

    connect(m_structureTree, &QTreeWidget::itemDoubleClicked, this, &StructureHierarchyWidget::onTreeItemDoubleClicked);
    connect(m_structureTree, &QTreeWidget::customContextMenuRequested, this, &StructureHierarchyWidget::onTreeCustomContextMenu);
    connect(m_structureTree, &QTreeWidget::itemChanged, this, &StructureHierarchyWidget::onTreeItemChanged);

    connect(m_metadataTree, &QTreeWidget::itemDoubleClicked, this, &StructureHierarchyWidget::onMetadataItemDoubleClicked);
    connect(m_metadataTree, &QTreeWidget::customContextMenuRequested, this, &StructureHierarchyWidget::onMetadataCustomContextMenu);

    connect(m_addVariableBtn, &QPushButton::clicked, this, &StructureHierarchyWidget::addVariableClicked);
    connect(m_addPointerBtn, &QPushButton::clicked, this, &StructureHierarchyWidget::addPointerClicked);
    connect(m_descriptionsBtn, &QPushButton::clicked, this, &StructureHierarchyWidget::manageDescriptionsClicked);
    connect(m_followPointerBtn, &QPushButton::clicked, this, &StructureHierarchyWidget::followPointerClicked);
    connect(m_removeNodeBtn, &QPushButton::clicked, this, &StructureHierarchyWidget::removeNodeClicked);
    connect(m_toggleMetadataBtn, &QPushButton::clicked, this, &StructureHierarchyWidget::onToggleMetadataClicked);
    connect(m_hexModeCheck, &QCheckBox::checkStateChanged, this, [this](Qt::CheckState state) {
        m_hexMode = (state == Qt::Checked);
        emit treeSelectionChanged();
    });
}

bool StructureHierarchyWidget::eventFilter(QObject* obj, QEvent* event) {
    if ((obj == m_structureTree || obj == m_metadataTree) && event->type() == QEvent::KeyPress) {
        auto* keyEvent = static_cast<QKeyEvent*>(event);

        // Do not intercept hotkeys if an item cell editor is actively open
        QWidget* focusW = QApplication::focusWidget();
        bool isEditing = focusW && (focusW != m_structureTree) && (focusW != m_structureTree->viewport()) &&
                         (focusW != m_metadataTree) && (focusW != m_metadataTree->viewport()) &&
                         (m_structureTree->isAncestorOf(focusW) || m_metadataTree->isAncestorOf(focusW));

        if (!isEditing) {
            if (keyEvent->matches(QKeySequence::Undo)) {
                keyEvent->accept();
                emit undoRequested();
                return true;
            }
            if (keyEvent->matches(QKeySequence::Redo)) {
                keyEvent->accept();
                emit redoRequested();
                return true;
            }
            if (keyEvent->matches(QKeySequence::SelectAll)) {
                keyEvent->accept();
                m_structureTree->selectAll();
                return true;
            }
            if (keyEvent->key() == Qt::Key_F2) {
                if (auto* cur = m_structureTree->currentItem(); cur && !isTemplateInheritedItem(cur)) {
                    keyEvent->accept();
                    m_structureTree->editItem(cur, 0);
                    return true;
                }
            }
            if (keyEvent->key() == Qt::Key_Return || keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_F) {
                keyEvent->accept();
                emit followPointerClicked();
                return true;
            }
            if (keyEvent->key() == Qt::Key_Delete || keyEvent->key() == Qt::Key_X) {
                keyEvent->accept();
                emit removeNodeClicked();
                return true;
            }
            if (keyEvent->key() == Qt::Key_V) {
                keyEvent->accept();
                emit addVariableClicked();
                return true;
            }
            if (keyEvent->key() == Qt::Key_P) {
                keyEvent->accept();
                emit addPointerClicked();
                return true;
            }
            if (keyEvent->key() == Qt::Key_D) {
                keyEvent->accept();
                emit manageDescriptionsClicked();
                return true;
            }
            if (keyEvent->key() == Qt::Key_E && !(keyEvent->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))) {
                QTreeWidgetItem* cur = (obj == m_metadataTree && m_metadataTree->currentItem())
                                           ? getTwinItem(m_metadataTree->currentItem())
                                           : m_structureTree->currentItem();
                if (!cur) {
                    auto sel = selectedItemsInOrder();
                    if (!sel.isEmpty()) {
                        cur = sel.first();
                    }
                }
                if (cur) {
                    keyEvent->accept();
                    openOffsetEditPopup(cur);
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(obj, event);
}

void StructureHierarchyWidget::populateFromNodes(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes, const QString& headerComment) {
    m_dynamicProjection = DynamicArrayProjection{};
    m_structureTree->blockSignals(true);
    m_metadataTree->blockSignals(true);
    m_structureTree->clear();
    m_metadataTree->clear();

    populateTreeFromHierarchyNodes(nodes);

    m_structureTree->expandAll();
    m_metadataTree->expandAll();
    m_structureTree->blockSignals(false);
    m_metadataTree->blockSignals(false);

    applyArrayTemplates(headerComment);
}

void StructureHierarchyWidget::clearInheritedTemplateChildren() {
    std::function<void(QTreeWidgetItem*)> purge = [&](QTreeWidgetItem* parent) {
        int count = parent ? parent->childCount() : m_structureTree->topLevelItemCount();
        for (int i = count - 1; i >= 0; --i) {
            QTreeWidgetItem* child = parent ? parent->child(i) : m_structureTree->topLevelItem(i);
            child->setData(0, ROLE_CONSUMED_TEMPLATE_ITEM, QVariant());
            if (child->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool()) {
                QTreeWidgetItem* meta = getTwinItem(child);
                delete child;
                if (meta) {
                    delete meta;
                }
            } else {
                purge(child);
            }
        }
    };
    purge(nullptr);
}

void StructureHierarchyWidget::cloneTemplateSubtree(QTreeWidgetItem* templateParent, QTreeWidgetItem* targetParent) {
    if (!templateParent || !targetParent || templateParent == targetParent)
        return;

    QTreeWidgetItem* targetMetaParent = getTwinItem(targetParent);
    if (!targetMetaParent)
        return;

    for (int i = 0; i < templateParent->childCount(); ++i) {
        QTreeWidgetItem* srcLeft = templateParent->child(i);
        QTreeWidgetItem* srcRight = getTwinItem(srcLeft);

        int32_t offsetVal = srcLeft->data(2, Qt::UserRole).isValid() ? srcLeft->data(2, Qt::UserRole).toInt()
                                                                     : srcLeft->data(1, Qt::UserRole).toInt();
        QString delimiter = srcLeft->data(2, Qt::UserRole + 1).isValid() ? srcLeft->data(2, Qt::UserRole + 1).toString()
                                                                         : srcLeft->data(1, Qt::UserRole + 1).toString();
        QString sizeStr = srcRight ? srcRight->text(META_COL_SIZE) : "";

        const bool isDark = (GlobalSettings::activeTheme.compare("Light", Qt::CaseInsensitive) != 0);
        const QColor inheritedCol = isDark ? QColor("#949CAE") : QColor("#757D8B");

        auto* dstLeft = new QTreeWidgetItem(targetParent);
        dstLeft->setText(0, srcLeft->text(0));
        dstLeft->setForeground(0, QBrush(inheritedCol));
        dstLeft->setFlags(dstLeft->flags() & ~Qt::ItemIsEditable);

        auto* dstRight = new QTreeWidgetItem(targetMetaParent);
        dstRight->setText(META_COL_SIZE, sizeStr);
        dstRight->setForeground(META_COL_SIZE, QBrush(inheritedCol));

        QString offsetHex = QString("%1").arg(std::abs(offsetVal), 2, 16, QChar('0')).toUpper();
        QString displayOffset = (offsetVal < 0 ? "-0x" : "+0x") + offsetHex;
        dstRight->setText(META_COL_OFFSET, displayOffset);
        dstRight->setForeground(META_COL_OFFSET, QBrush(inheritedCol));
        dstRight->setToolTip(META_COL_OFFSET, "Inherited from array template — edit offset under the template node.");

        setTwinItems(dstLeft, dstRight);

        dstLeft->setData(1, Qt::UserRole, offsetVal);
        dstLeft->setData(2, Qt::UserRole, offsetVal);
        dstLeft->setData(1, Qt::UserRole + 1, delimiter);
        dstLeft->setData(2, Qt::UserRole + 1, delimiter);
        dstLeft->setData(1, Qt::UserRole + 3, false);
        dstLeft->setData(2, Qt::UserRole + 3, false);

        dstRight->setData(1, Qt::UserRole, offsetVal);
        dstRight->setData(2, Qt::UserRole, offsetVal);
        dstRight->setData(1, Qt::UserRole + 1, delimiter);
        dstRight->setData(2, Qt::UserRole + 1, delimiter);
        dstRight->setData(1, Qt::UserRole + 3, false);
        dstRight->setData(2, Qt::UserRole + 3, false);

        QVariant notesVar = srcLeft->data(0, Qt::UserRole + 2);
        if (notesVar.isValid()) {
            dstLeft->setData(0, Qt::UserRole + 2, notesVar);
            dstLeft->setToolTip(0, notesVar.toStringList().join("\n"));
        }

        if (srcLeft->data(0, Qt::UserRole + 6).toBool()) {
            dstLeft->setData(0, Qt::UserRole + 5, srcLeft->data(0, Qt::UserRole + 5));
            dstLeft->setData(0, Qt::UserRole + 6, true);
        }

        bool srcIsInherited = srcLeft->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool();
        QTreeWidgetItem* realSource = srcIsInherited ? getTemplateSourceItem(srcLeft) : srcLeft;
        if (!realSource) {
            realSource = srcLeft;
        }

        dstLeft->setData(0, ROLE_IS_TEMPLATE_INHERITED, true);
        dstLeft->setData(0, ROLE_TEMPLATE_SOURCE_ITEM, QVariant::fromValue(static_cast<void*>(realSource)));
        dstRight->setData(0, ROLE_IS_TEMPLATE_INHERITED, true);
        dstRight->setData(0, ROLE_TEMPLATE_SOURCE_ITEM, QVariant::fromValue(static_cast<void*>(realSource)));

        if (auto* consumed = getConsumedTemplateItem(srcLeft)) {
            dstLeft->setData(0, ROLE_CONSUMED_TEMPLATE_ITEM, QVariant::fromValue(static_cast<void*>(consumed)));
            dstRight->setData(0, ROLE_CONSUMED_TEMPLATE_ITEM, QVariant::fromValue(static_cast<void*>(consumed)));
        }

        cloneTemplateSubtree(srcLeft, dstLeft);
        dstLeft->setExpanded(true);
        dstRight->setExpanded(true);
    }
}

void StructureHierarchyWidget::applyArrayTemplates(const QString& headerComment) {
    if (!m_structureTree || !m_metadataTree)
        return;

    m_structureTree->blockSignals(true);
    m_metadataTree->blockSignals(true);
    m_isSyncingExpand = true;

    clearInheritedTemplateChildren();

    struct ArrayMember {
        QTreeWidgetItem* item = nullptr;
        int64_t relOffset = 0;
    };

    auto applyInheritanceToMembers = [&](std::vector<ArrayMember>& members, uint32_t arrayStride) {
        if (members.empty())
            return;

        std::stable_sort(members.begin(), members.end(),
                         [](const ArrayMember& a, const ArrayMember& b) { return a.relOffset < b.relOffset; });

        QTreeWidgetItem* primaryTemplate = nullptr;
        std::map<int64_t, QTreeWidgetItem*> slotTemplates;

        for (const auto& m : members) {
            if (!m.item || m.item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                continue;
            if (m.item->childCount() == 0 || !isPointerItem(m.item))
                continue;

            if (!primaryTemplate) {
                primaryTemplate = m.item;
            }
            if (arrayStride > 0) {
                int64_t slotOff = m.relOffset % static_cast<int64_t>(arrayStride);
                if (slotTemplates.find(slotOff) == slotTemplates.end()) {
                    slotTemplates[slotOff] = m.item;
                }
            }
        }

        if (!primaryTemplate)
            return;

        std::set<int64_t> divergentSlots;
        std::map<int64_t, QString> templateSlotNonPtrSizes;
        if (arrayStride > 0) {
            int64_t primarySlotIdx = -1;
            for (const auto& m : members) {
                if (m.item == primaryTemplate) {
                    primarySlotIdx = m.relOffset / static_cast<int64_t>(arrayStride);
                    break;
                }
            }

            if (primarySlotIdx >= 0) {
                for (const auto& m : members) {
                    if (!m.item || m.item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                        continue;
                    int64_t slotIdx = m.relOffset / static_cast<int64_t>(arrayStride);
                    if (slotIdx == primarySlotIdx && !isPointerItem(m.item)) {
                        int64_t slotOff = m.relOffset % static_cast<int64_t>(arrayStride);
                        QTreeWidgetItem* meta = getTwinItem(m.item);
                        QString sz = meta ? meta->text(META_COL_SIZE).trimmed().toLower() : "";
                        if (!sz.isEmpty()) {
                            templateSlotNonPtrSizes[slotOff] = sz;
                        }
                    }
                }
            }

            for (const auto& m : members) {
                if (!m.item || m.item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                    continue;

                int64_t slotIdx = m.relOffset / static_cast<int64_t>(arrayStride);
                int64_t slotOff = m.relOffset % static_cast<int64_t>(arrayStride);

                auto tmplIt = slotTemplates.find(slotOff);
                if (tmplIt != slotTemplates.end()) {
                    if (m.item->childCount() > 0 && m.item != tmplIt->second) {
                        divergentSlots.insert(slotIdx);
                        continue;
                    }
                    if (!isPointerItem(m.item) || isArrayItem(m.item) ||
                        !m.item->data(0, Qt::UserRole + 2).toStringList().isEmpty()) {
                        divergentSlots.insert(slotIdx);
                        continue;
                    }
                } else {
                    if (m.item->childCount() > 0) {
                        divergentSlots.insert(slotIdx);
                        continue;
                    }
                    auto szIt = templateSlotNonPtrSizes.find(slotOff);
                    if (szIt != templateSlotNonPtrSizes.end()) {
                        if (isPointerItem(m.item)) {
                            divergentSlots.insert(slotIdx);
                            continue;
                        }
                        QTreeWidgetItem* meta = getTwinItem(m.item);
                        QString sz = meta ? meta->text(META_COL_SIZE).trimmed().toLower() : "";
                        if (!sz.isEmpty() && sz != szIt->second) {
                            divergentSlots.insert(slotIdx);
                            continue;
                        }
                    }
                }
            }
        }

        for (const auto& m : members) {
            QTreeWidgetItem* sibling = m.item;
            if (!sibling || sibling == primaryTemplate || sibling->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                continue;
            if (sibling->childCount() > 0 || !isPointerItem(sibling) || isArrayItem(sibling))
                continue;
            if (!sibling->data(0, Qt::UserRole + 2).toStringList().isEmpty())
                continue;

            QTreeWidgetItem* tmpl = nullptr;
            if (arrayStride > 0) {
                int64_t slotIdx = m.relOffset / static_cast<int64_t>(arrayStride);
                if (divergentSlots.count(slotIdx) > 0)
                    continue;

                int64_t slotOff = m.relOffset % static_cast<int64_t>(arrayStride);
                auto it = slotTemplates.find(slotOff);
                if (it != slotTemplates.end()) {
                    tmpl = it->second;
                }
            } else {
                tmpl = primaryTemplate;
            }

            if (tmpl && tmpl != sibling) {
                sibling->setData(0, ROLE_CONSUMED_TEMPLATE_ITEM, QVariant::fromValue(static_cast<void*>(tmpl)));
                cloneTemplateSubtree(tmpl, sibling);
                sibling->setExpanded(false);
                if (auto* metaSibling = getTwinItem(sibling)) {
                    metaSibling->setExpanded(false);
                }
            }
        }
    };

    auto applyToContainer = [&](QTreeWidgetItem* parentNode, uint32_t containerArrOffset, uint32_t containerTotalBytes,
                                uint32_t containerStride) {
        if (containerTotalBytes == 0)
            return;

        int count = parentNode ? parentNode->childCount() : m_structureTree->topLevelItemCount();
        std::vector<ArrayMember> members;
        members.reserve(static_cast<size_t>(count));

        for (int i = 0; i < count; ++i) {
            QTreeWidgetItem* child = parentNode ? parentNode->child(i) : m_structureTree->topLevelItem(i);
            if (child->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                continue;

            int32_t sOffset = getNodeOffsetValue(child);
            int64_t rel = static_cast<int64_t>(sOffset) - static_cast<int64_t>(containerArrOffset);
            if (rel >= 0 && rel < static_cast<int64_t>(containerTotalBytes)) {
                members.push_back({child, rel});
            }
        }

        applyInheritanceToMembers(members, containerStride);
    };

    // Process all container parents bottom-up (post-order) so nested arrays within arrays
    // resolve inner templates before outer arrays clone them across sibling pointers.
    std::function<void(QTreeWidgetItem*)> processNode = [&](QTreeWidgetItem* parent) {
        int count = parent ? parent->childCount() : m_structureTree->topLevelItemCount();

        for (int i = 0; i < count; ++i) {
            QTreeWidgetItem* child = parent ? parent->child(i) : m_structureTree->topLevelItem(i);
            if (!child->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool()) {
                processNode(child);
            }
        }

        // Sub-case B: Inline array sibling(s) under `parent` providing templates to sibling pointers within their range
        for (int i = 0; i < count; ++i) {
            QTreeWidgetItem* item = parent ? parent->child(i) : m_structureTree->topLevelItem(i);
            if (item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                continue;

            uint32_t arrTotalBytes = 0;
            uint32_t arrStride = 0;
            if (isInlineArrayItem(item) && parseArrayDimensions(item, arrTotalBytes, arrStride) && arrTotalBytes > 0) {
                int32_t arrOffset = getNodeOffsetValue(item);
                std::vector<ArrayMember> members;

                for (int c = 0; c < item->childCount(); ++c) {
                    QTreeWidgetItem* arrChild = item->child(c);
                    if (arrChild->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                        continue;
                    int64_t rel = static_cast<int64_t>(getNodeOffsetValue(arrChild));
                    if (rel >= 0 && rel < static_cast<int64_t>(arrTotalBytes)) {
                        members.push_back({arrChild, rel});
                    }
                }

                for (int s = 0; s < count; ++s) {
                    QTreeWidgetItem* sibling = parent ? parent->child(s) : m_structureTree->topLevelItem(s);
                    if (sibling == item || sibling->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool() || isInlineArrayItem(sibling))
                        continue;
                    int64_t rel = static_cast<int64_t>(getNodeOffsetValue(sibling)) - static_cast<int64_t>(arrOffset);
                    if (rel >= 0 && rel < static_cast<int64_t>(arrTotalBytes)) {
                        members.push_back({sibling, rel});
                    }
                }

                applyInheritanceToMembers(members, arrStride);
            }
        }

        // Sub-case C: Pointer-to-array parent containing both template |0x.. and sibling +0x.. children
        if (parent != nullptr && isArrayItem(parent) && isPointerItem(parent)) {
            uint32_t pTotalBytes = 0;
            uint32_t pStride = 0;
            if (parseArrayDimensions(parent, pTotalBytes, pStride)) {
                applyToContainer(parent, 0, pTotalBytes, pStride);
            }
        }
    };

    processNode(nullptr);

    // Sub-case A: Root-level array declaration in headerComment
    uint32_t rootTotalBytes = 0;
    uint32_t rootStride = 0;
    if (!headerComment.trimmed().isEmpty() && parseArrayDimensionsFromText(headerComment, rootTotalBytes, rootStride)) {
        applyToContainer(nullptr, 0, rootTotalBytes, rootStride);
    }

    m_isSyncingExpand = false;
    m_structureTree->blockSignals(false);
    m_metadataTree->blockSignals(false);
}

void StructureHierarchyWidget::populateTreeFromHierarchyNodes(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes,
                                                              QTreeWidgetItem* parentItem, QTreeWidgetItem* metaParentItem) {
    QRegularExpression offsetRx("^((?:\\|[\\+\\-]?|[\\+\\-])0x[0-9a-fA-F]+)(?:([=\\s\\|]+)(.*))?$");

    for (const auto& node : nodes) {
        auto match = offsetRx.match(node->content.trimmed());
        if (match.hasMatch()) {
            QString rawOffset = match.captured(1);
            QString delimiter = match.captured(2);
            QString desc = match.captured(3).trimmed();

            bool isArrayChild = rawOffset.startsWith("|+") || rawOffset.startsWith("|-");
            bool isArrayElem = !isArrayChild && rawOffset.startsWith('|');
            if (isArrayChild) {
                rawOffset = rawOffset.mid(1);
            } else if (isArrayElem) {
                rawOffset = rawOffset.mid(1);
            }

            QString sign = rawOffset.startsWith('-') ? "-" : (rawOffset.startsWith('+') ? "+" : "");
            QString hexPart = (rawOffset.startsWith('-') || rawOffset.startsWith('+')) ? rawOffset.mid(1) : rawOffset;
            if (hexPart.startsWith("0x", Qt::CaseInsensitive)) {
                hexPart = hexPart.mid(2);
            }

            bool ok = false;
            int32_t offsetVal = hexPart.toInt(&ok, 16);
            if (sign == "-")
                offsetVal = -offsetVal;

            QString sizeStr;
            QString cleanDesc;
            parseSizeAndDescription(desc, sizeStr, cleanDesc);

            // Left Tree Item: Clean Description / Name
            auto* leftItem = new QTreeWidgetItem(parentItem ? parentItem : m_structureTree->invisibleRootItem());
            leftItem->setText(0, cleanDesc);
            leftItem->setData(0, ROLE_LAST_VALID_NAME, cleanDesc);
            leftItem->setFlags(leftItem->flags() | Qt::ItemIsEditable);

            // Right Grid Item: Pinned Size, Offset, Resolved RAM, Pointer Val
            auto* rightItem = new QTreeWidgetItem(metaParentItem ? metaParentItem : m_metadataTree->invisibleRootItem());
            rightItem->setText(META_COL_SIZE, sizeStr);

            QString offsetHex = QString("%1").arg(std::abs(offsetVal), 2, 16, QChar('0')).toUpper();
            QString displayOffset;
            if (isArrayChild) {
                displayOffset = "|+" + (offsetVal < 0 ? QString("-") : QString("")) + "0x" + offsetHex;
            } else if (isArrayElem) {
                displayOffset = "|" + (offsetVal < 0 ? QString("-") : QString("")) + "0x" + offsetHex;
            } else {
                displayOffset = (offsetVal < 0 ? "-0x" : "+0x") + offsetHex;
            }

            rightItem->setText(META_COL_OFFSET, displayOffset);

            // Bidirectional $O(1)$ Twin Linking
            setTwinItems(leftItem, rightItem);

            // Backwards-compatible data role storage
            leftItem->setData(1, Qt::UserRole, offsetVal);
            leftItem->setData(2, Qt::UserRole, offsetVal);
            leftItem->setData(1, Qt::UserRole + 1, delimiter.isEmpty() ? "=" : delimiter);
            leftItem->setData(2, Qt::UserRole + 1, delimiter.isEmpty() ? "=" : delimiter);
            leftItem->setData(1, Qt::UserRole + 3, isArrayElem);
            leftItem->setData(2, Qt::UserRole + 3, isArrayElem);

            rightItem->setData(1, Qt::UserRole, offsetVal);
            rightItem->setData(2, Qt::UserRole, offsetVal);
            rightItem->setData(1, Qt::UserRole + 1, delimiter.isEmpty() ? "=" : delimiter);
            rightItem->setData(2, Qt::UserRole + 1, delimiter.isEmpty() ? "=" : delimiter);
            rightItem->setData(1, Qt::UserRole + 3, isArrayElem);
            rightItem->setData(2, Qt::UserRole + 3, isArrayElem);

            QStringList notes;
            for (const auto& child : node->children) {
                bool isChildOffset =
                    child->content.startsWith("+0x", Qt::CaseInsensitive) || child->content.startsWith("-0x", Qt::CaseInsensitive) ||
                    child->content.startsWith("|0x", Qt::CaseInsensitive) || child->content.startsWith("|+0x", Qt::CaseInsensitive) ||
                    child->content.startsWith("|-0x", Qt::CaseInsensitive);
                if (!isChildOffset) {
                    notes.append(child->content);
                }
            }
            if (!notes.empty()) {
                leftItem->setData(0, Qt::UserRole + 2, notes);
                leftItem->setToolTip(0, notes.join("\n"));
            }

            std::vector<std::shared_ptr<CodeNoteNode>> pointerChildren;
            for (const auto& child : node->children) {
                bool isChildOffset =
                    child->content.startsWith("+0x", Qt::CaseInsensitive) || child->content.startsWith("-0x", Qt::CaseInsensitive) ||
                    child->content.startsWith("|0x", Qt::CaseInsensitive) || child->content.startsWith("|+0x", Qt::CaseInsensitive) ||
                    child->content.startsWith("|-0x", Qt::CaseInsensitive);
                if (isChildOffset) {
                    pointerChildren.push_back(child);
                }
            }

            if (!pointerChildren.empty()) {
                populateTreeFromHierarchyNodes(pointerChildren, leftItem, rightItem);
            }
        }
    }
}

std::optional<uint32_t> StructureHierarchyWidget::readMemoryDword(uint32_t address, const std::vector<uint8_t>& snapshotMemory) const {
    return StructureAnalyzer::readMemoryDword(address, m_manager, snapshotMemory);
}

bool StructureHierarchyWidget::isValidPointerForNode(uint32_t rawVal, QTreeWidgetItem* ptrNode) const {
    if (rawVal == 0 || !m_manager)
        return false;
    if (m_manager->isValidPointerTarget(rawVal))
        return true;

    if (ptrNode) {
        for (int c = 0; c < ptrNode->childCount(); ++c) {
            QTreeWidgetItem* child = ptrNode->child(c);
            QTreeWidgetItem* childMeta = getTwinItem(child);
            QString cSize = childMeta ? childMeta->text(META_COL_SIZE).toLower() : "";
            QString cDesc = child->text(0).toLower();
            if (cSize.contains("ascii") || cSize.contains("8-bit") || cSize.contains("16-bit") || cSize.contains("byte") ||
                cDesc.contains("[ascii]")) {
                return m_manager->isValidPointerTarget(rawVal & ~3U);
            }
        }
    }
    return false;
}

uint32_t StructureHierarchyWidget::resolveNodeAddress(QTreeWidgetItem* item, uint32_t currentBaseAddress,
                                                      const std::vector<uint8_t>& snapshotMemory, bool rootArr) {
    if (!item || !m_manager || currentBaseAddress == 0)
        return 0;

    // Resolve base from emulator manager
    uint32_t base = m_manager->unnormalizeAddress(QString::number(currentBaseAddress, 16));
    if (base == 0)
        return 0;

    uint32_t currentAddress = base;

    if (!rootArr) {
        auto basePtr = readMemoryDword(base, snapshotMemory);
        if (basePtr.has_value() && m_manager->isValidPointerTarget(basePtr.value())) {
            currentAddress = m_manager->unnormalizeAddress(QString::number(basePtr.value(), 16));
        }
    }

    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (!hierItem)
        return 0;

    std::vector<QTreeWidgetItem*> lineage;
    QTreeWidgetItem* curr = hierItem;
    while (curr) {
        lineage.push_back(curr);
        curr = curr->parent();
    }
    std::reverse(lineage.begin(), lineage.end());

    for (size_t i = 0; i < lineage.size(); ++i) {
        auto* node = lineage[i];
        int32_t offset = node->data(2, Qt::UserRole).isValid() ? node->data(2, Qt::UserRole).toInt() : node->data(1, Qt::UserRole).toInt();
        currentAddress += static_cast<uint32_t>(offset);

        if (node != hierItem && isPointerItem(node)) {
            auto ptrVal = readMemoryDword(currentAddress, snapshotMemory);
            if (ptrVal.has_value() && isValidPointerForNode(ptrVal.value(), node)) {
                currentAddress = m_manager->unnormalizeAddress(QString::number(ptrVal.value(), 16));
            } else {
                return 0;
            }
        }
    }
    return currentAddress;
}

QTreeWidgetItem* StructureHierarchyWidget::findItemForAddress(uint32_t address, uint32_t currentBaseAddress,
                                                              const std::vector<uint8_t>& snapshotMemory, bool rootArr) {
    if (!m_manager || address == 0 || currentBaseAddress == 0)
        return nullptr;

    QTreeWidgetItem* targetItem = nullptr;
    QTreeWidgetItem* fallbackInlineArrayMatch = nullptr;

    std::function<void(QTreeWidgetItem*)> search = [&](QTreeWidgetItem* item) {
        if (targetItem)
            return;
        QVariant cachedVar = item->data(0, ROLE_CACHED_RESOLVED_ADDR);
        uint32_t resolved = cachedVar.isValid() ? cachedVar.toUInt()
                                                : resolveNodeAddress(item, currentBaseAddress, snapshotMemory, rootArr);
        if (resolved == address) {
            if (isInlineArrayItem(item) && item->childCount() > 0) {
                if (!fallbackInlineArrayMatch) {
                    fallbackInlineArrayMatch = item;
                }
            } else {
                targetItem = item;
                return;
            }
        }
        for (int i = 0; i < item->childCount(); ++i) {
            search(item->child(i));
        }
    };

    for (int i = 0; i < m_structureTree->topLevelItemCount(); ++i) {
        search(m_structureTree->topLevelItem(i));
        if (targetItem)
            break;
    }
    return targetItem ? targetItem : fallbackInlineArrayMatch;
}

bool StructureHierarchyWidget::locateAndSelectAddress(uint32_t address, uint32_t currentBaseAddress,
                                                      const std::vector<uint8_t>& snapshotMemory, bool rootArr) {
    if (!m_manager || address == 0 || currentBaseAddress == 0)
        return false;

    QTreeWidgetItem* targetItem = findItemForAddress(address, currentBaseAddress, snapshotMemory, rootArr);

    if (targetItem) {
        // Expand all ancestors to make the item visible in the tree
        QTreeWidgetItem* p = targetItem->parent();
        while (p) {
            p->setExpanded(true);
            if (auto* metaTwin = getTwinItem(p)) {
                metaTwin->setExpanded(true);
            }
            p = p->parent();
        }

        // Preserve horizontal scroll position across navigation to prevent unexpected view shifts
        int savedTreeHScroll = m_structureTree->horizontalScrollBar() ? m_structureTree->horizontalScrollBar()->value() : 0;
        int savedMetaHScroll = m_metadataTree->horizontalScrollBar() ? m_metadataTree->horizontalScrollBar()->value() : 0;

        m_structureTree->setCurrentItem(targetItem);
        if (auto* metaItem = getTwinItem(targetItem)) {
            m_metadataTree->setCurrentItem(metaItem);
        }
        m_structureTree->scrollToItem(targetItem, QAbstractItemView::PositionAtCenter);
        m_structureTree->setFocus();

        if (m_structureTree->horizontalScrollBar()) {
            m_structureTree->horizontalScrollBar()->setValue(savedTreeHScroll);
        }
        if (m_metadataTree->horizontalScrollBar()) {
            m_metadataTree->horizontalScrollBar()->setValue(savedMetaHScroll);
        }
        return true;
    }
    return false;
}

void StructureHierarchyWidget::recalculateTreeAddresses(uint32_t currentBaseAddress, const std::vector<uint8_t>& snapshotMemory,
                                                        bool rootArr) {
    if (!m_manager || currentBaseAddress == 0)
        return;

    // Block tree signals during internal address and pointer calculations to prevent spurious itemChanged events
    m_structureTree->blockSignals(true);
    m_metadataTree->blockSignals(true);

    uint32_t base = m_manager->unnormalizeAddress(QString::number(currentBaseAddress, 16));

    uint32_t initialParentBase = base;
    bool initialValid = (base != 0);

    if (!rootArr) {
        auto basePtr = readMemoryDword(base, snapshotMemory);
        if (basePtr.has_value() && m_manager->isValidPointerTarget(basePtr.value())) {
            initialParentBase = m_manager->unnormalizeAddress(QString::number(basePtr.value(), 16));
        }
    }

    std::function<void(QTreeWidgetItem*, uint32_t, bool)> updateNode = [&](QTreeWidgetItem* node, uint32_t parentBase, bool parentValid) {
        QTreeWidgetItem* meta = getTwinItem(node);

        if (!parentValid || parentBase == 0) {
            node->setData(0, ROLE_CACHED_RESOLVED_ADDR, 0U);
            node->setData(0, Qt::UserRole + 4, 0U);
            if (meta) {
                meta->setText(META_COL_RESOLVED, "N/A");
                meta->setText(META_COL_VALUE, "N/A");
                meta->setForeground(META_COL_RESOLVED, QColor(140, 140, 140));
                meta->setForeground(META_COL_VALUE, QColor(140, 140, 140));
            }

            for (int i = 0; i < node->childCount(); ++i) {
                updateNode(node->child(i), 0, false);
            }
            return;
        }

        int32_t offset = node->data(2, Qt::UserRole).isValid() ? node->data(2, Qt::UserRole).toInt() : node->data(1, Qt::UserRole).toInt();
        uint32_t resolved = parentBase + static_cast<uint32_t>(offset);
        node->setData(0, ROLE_CACHED_RESOLVED_ADDR, resolved);

        QString displayAddr = m_manager->formatDisplayAddress(resolved);
        if (meta) {
            meta->setText(META_COL_RESOLVED, "0x" + displayAddr);
            meta->setForeground(META_COL_RESOLVED, palette().color(QPalette::Text));
        }

        auto valOpt = readMemoryDword(resolved, snapshotMemory);
        uint32_t nextBase = 0;
        bool nextValid = false;
        const bool isPtr = isPointerItem(node);
        const bool isInlineArr = isInlineArrayItem(node);
        const QString sizeTag = meta ? meta->text(META_COL_SIZE) : "";

        if (valOpt.has_value()) {
            uint32_t rawVal = valOpt.value();
            bool valChanged = false;
            QVariant prevAddrVar = node->data(0, ROLE_PREV_RAW_ADDR);
            QVariant prevValVar = node->data(0, ROLE_PREV_RAW_VAL);
            if (prevAddrVar.isValid() && prevValVar.isValid() && prevAddrVar.toUInt() == resolved && prevValVar.toUInt() != rawVal) {
                valChanged = true;
            }
            node->setData(0, ROLE_PREV_RAW_ADDR, resolved);
            node->setData(0, ROLE_PREV_RAW_VAL, rawVal);

            if (meta) {
                const bool isDark = (GlobalSettings::activeTheme.compare("Light", Qt::CaseInsensitive) != 0);
                QString dispVal = formatReadOnlyValue(rawVal, resolved, sizeTag, isPtr, snapshotMemory);
                meta->setText(META_COL_VALUE, dispVal);
                if (valChanged) {
                    meta->setForeground(META_COL_VALUE, isDark ? QColor("#78FFBC") : QColor("#076B3E"));
                    meta->setBackground(META_COL_VALUE, isDark ? QColor(48, 240, 155, 70) : QColor(32, 192, 118, 55));
                } else {
                    meta->setForeground(META_COL_VALUE, isPtr ? (isDark ? QColor("#FF7B72") : QColor("#B91C1C"))
                                                              : palette().color(QPalette::Text));
                    meta->setBackground(META_COL_VALUE, QBrush());
                }
            }

            if (isPtr) {
                if (isValidPointerForNode(rawVal, node)) {
                    nextBase = m_manager->unnormalizeAddress(QString::number(rawVal, 16));
                    nextValid = true;
                    node->setData(0, Qt::UserRole + 4, nextBase);
                } else {
                    nextValid = false;
                    node->setData(0, Qt::UserRole + 4, 0);
                }
            } else if (isInlineArr) {
                nextBase = resolved;
                nextValid = true;
                node->setData(0, Qt::UserRole + 4, 0);
            }
        } else {
            if (meta) {
                meta->setText(META_COL_VALUE, "N/A");
                meta->setForeground(META_COL_VALUE, QColor(140, 140, 140));
                meta->setBackground(META_COL_VALUE, QBrush());
            }
            if (isInlineArr) {
                nextBase = resolved;
                nextValid = true;
            } else {
                nextValid = false;
            }
            node->setData(0, Qt::UserRole + 4, 0);
        }

        for (int i = 0; i < node->childCount(); ++i) {
            updateNode(node->child(i), nextBase, nextValid);
        }
    };

    for (int i = 0; i < m_structureTree->topLevelItemCount(); ++i) {
        updateNode(m_structureTree->topLevelItem(i), initialParentBase, initialValid);
    }

    m_structureTree->blockSignals(false);
    m_metadataTree->blockSignals(false);
}

void StructureHierarchyWidget::collectScopes(std::vector<ScopeCandidate>& candidateScopes, uint32_t currentBaseAddress,
                                             const std::vector<uint8_t>& snapshotMemory, bool rootArr) {
    std::function<void(QTreeWidgetItem*, int)> collect = [&](QTreeWidgetItem* item, int depth) {
        uint32_t derefBase = item->data(0, Qt::UserRole + 4).toUInt();
        uint32_t arraySize = 0;
        uint32_t arrayStride = 0;
        bool isArray = parseArrayDimensions(item, arraySize, arrayStride);

        if (derefBase != 0) {
            candidateScopes.push_back({item, derefBase, depth, isArray, arraySize});
        } else if (isArray && arraySize > 0) {
            QVariant cachedVar = item->data(0, ROLE_CACHED_RESOLVED_ADDR);
            uint32_t nodeAddr = cachedVar.isValid() ? cachedVar.toUInt()
                                                    : resolveNodeAddress(item, currentBaseAddress, snapshotMemory, rootArr);
            if (nodeAddr != 0) {
                candidateScopes.push_back({item, nodeAddr, depth, true, arraySize});
            }
        }

        for (int i = 0; i < item->childCount(); ++i) {
            collect(item->child(i), depth + 1);
        }
    };

    for (int i = 0; i < m_structureTree->topLevelItemCount(); ++i) {
        collect(m_structureTree->topLevelItem(i), 1);
    }
}

void StructureHierarchyWidget::updateDynamicArraySelection(uint32_t selectedAddr, uint32_t currentBaseAddress,
                                                           const std::vector<uint8_t>& snapshotMemory, bool rootArr,
                                                           const QString& headerComment) {
    if (!m_manager || selectedAddr == 0 || currentBaseAddress == 0) {
        m_dynamicProjection = DynamicArrayProjection{};
        return;
    }

    // Keep current dynamic projection alive while navigating inside its projected target chain
    if (m_dynamicProjection.templateFieldItem != nullptr && m_dynamicProjection.elementFieldAddr != 0) {
        if (selectedAddr == m_dynamicProjection.elementFieldAddr) {
            return;
        }
        for (uint32_t projAddr : m_dynamicProjection.activeAddresses) {
            if (selectedAddr >= projAddr && selectedAddr < projAddr + 4) {
                return;
            }
        }
    }

    // Check if selectedAddr falls inside any defined array that has a matching element template
    bool matchedIsRoot = false;
    QTreeWidgetItem* matchedArray = nullptr;
    QTreeWidgetItem* matchedTemplate = nullptr;
    uint32_t matchedElemFieldAddr = 0;
    int32_t matchedOffsetInArray = 0;
    int bestDepth = -1;

    struct CandidateTemplate {
        QTreeWidgetItem* item = nullptr;
        int64_t relOffset = 0;
    };

    auto evaluateArrayMatch = [&](bool isRoot, QTreeWidgetItem* arrayNode, uint32_t arrBase, uint32_t arrSize, uint32_t arrStride,
                                  std::vector<CandidateTemplate>& candidates, int depth) {
        if (arrBase == 0 || arrSize == 0 || selectedAddr < arrBase || selectedAddr >= arrBase + arrSize)
            return;
        if (candidates.empty() || depth < bestDepth)
            return;

        std::stable_sort(candidates.begin(), candidates.end(),
                         [](const CandidateTemplate& a, const CandidateTemplate& b) { return a.relOffset < b.relOffset; });

        QTreeWidgetItem* firstTemplate = nullptr;
        for (const auto& c : candidates) {
            if (c.item && !c.item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool() && c.item->childCount() > 0 && isPointerItem(c.item)) {
                firstTemplate = c.item;
                break;
            }
        }
        if (!firstTemplate)
            return;

        uint32_t delta = selectedAddr - arrBase;
        uint32_t fieldAddr = selectedAddr;
        QTreeWidgetItem* chosenTemplate = nullptr;

        if (arrStride > 0) {
            int32_t elemFieldOff = static_cast<int32_t>(delta % arrStride);
            if (arrStride >= 4) {
                elemFieldOff &= ~3;
                fieldAddr = arrBase + (delta - (delta % arrStride)) + static_cast<uint32_t>(elemFieldOff);
            }

            std::map<int64_t, QTreeWidgetItem*> slotTemplates;
            for (const auto& c : candidates) {
                if (!c.item || c.item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool() || c.item->childCount() == 0 || !isPointerItem(c.item))
                    continue;
                int64_t cOff = c.relOffset % static_cast<int64_t>(arrStride);
                if (slotTemplates.find(cOff) == slotTemplates.end()) {
                    slotTemplates[cOff] = c.item;
                }
            }

            int64_t clickedSlotIdx = static_cast<int64_t>(delta / arrStride);
            bool slotHasIndependentStructure = false;
            for (const auto& c : candidates) {
                if (!c.item || c.item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                    continue;
                int64_t cSlotIdx = c.relOffset / static_cast<int64_t>(arrStride);
                if (cSlotIdx != clickedSlotIdx)
                    continue;
                int64_t cOff = c.relOffset % static_cast<int64_t>(arrStride);
                auto tmplIt = slotTemplates.find(cOff);
                if (tmplIt != slotTemplates.end()) {
                    if ((c.item->childCount() > 0 && c.item != tmplIt->second) || !isPointerItem(c.item) || isArrayItem(c.item) ||
                        !c.item->data(0, Qt::UserRole + 2).toStringList().isEmpty()) {
                        slotHasIndependentStructure = true;
                        break;
                    }
                } else if (c.item->childCount() > 0) {
                    slotHasIndependentStructure = true;
                    break;
                }
            }

            if (!slotHasIndependentStructure) {
                auto tmplIt = slotTemplates.find(elemFieldOff);
                if (tmplIt != slotTemplates.end()) {
                    chosenTemplate = tmplIt->second;
                }
            }
        } else {
            fieldAddr = arrBase + (delta & ~3U);
            chosenTemplate = firstTemplate;
        }

        if (chosenTemplate) {
            bestDepth = depth;
            matchedIsRoot = isRoot;
            matchedArray = arrayNode;
            matchedTemplate = chosenTemplate;
            matchedElemFieldAddr = fieldAddr;
            matchedOffsetInArray = static_cast<int32_t>(fieldAddr - arrBase);
        }
    };

    uint32_t rootHeaderArrSize = 0;
    uint32_t rootHeaderArrStride = 0;
    if (!headerComment.trimmed().isEmpty() && parseArrayDimensionsFromText(headerComment, rootHeaderArrSize, rootHeaderArrStride) &&
        rootHeaderArrSize > 0) {
        uint32_t base = m_manager->unnormalizeAddress(QString::number(currentBaseAddress, 16));
        uint32_t rootArrBase = 0;
        if (rootArr) {
            rootArrBase = base;
        } else if (base != 0) {
            auto basePtr = readMemoryDword(base, snapshotMemory);
            if (basePtr.has_value() && m_manager->isValidPointerTarget(basePtr.value())) {
                rootArrBase = m_manager->unnormalizeAddress(QString::number(basePtr.value(), 16));
            }
        }

        if (rootArrBase != 0) {
            std::vector<CandidateTemplate> rootCandidates;
            for (int i = 0; i < m_structureTree->topLevelItemCount(); ++i) {
                QTreeWidgetItem* topItem = m_structureTree->topLevelItem(i);
                if (topItem->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                    continue;
                int64_t off = static_cast<int64_t>(getNodeOffsetValue(topItem));
                if (off >= 0 && off < static_cast<int64_t>(rootHeaderArrSize)) {
                    rootCandidates.push_back({topItem, off});
                }
            }
            evaluateArrayMatch(true, nullptr, rootArrBase, rootHeaderArrSize, rootHeaderArrStride, rootCandidates, 0);
        }
    }

    std::function<void(QTreeWidgetItem*, int)> scanArrays = [&](QTreeWidgetItem* item, int depth) {
        if (item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
            return;

        uint32_t arrSize = 0;
        uint32_t arrStride = 0;
        if (parseArrayDimensions(item, arrSize, arrStride) && arrSize > 0) {
            bool isInline = isInlineArrayItem(item);
            uint32_t arrBase = item->data(0, Qt::UserRole + 4).toUInt();
            if (arrBase == 0 && isInline) {
                QVariant cachedVar = item->data(0, ROLE_CACHED_RESOLVED_ADDR);
                arrBase = cachedVar.isValid() ? cachedVar.toUInt()
                                              : resolveNodeAddress(item, currentBaseAddress, snapshotMemory, rootArr);
            }

            if (arrBase != 0) {
                std::vector<CandidateTemplate> candidates;
                for (int c = 0; c < item->childCount(); ++c) {
                    QTreeWidgetItem* ch = item->child(c);
                    if (ch->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
                        continue;
                    int64_t off = static_cast<int64_t>(getNodeOffsetValue(ch));
                    if (off >= 0 && off < static_cast<int64_t>(arrSize)) {
                        candidates.push_back({ch, off});
                    }
                }

                if (isInline) {
                    QTreeWidgetItem* parent = item->parent();
                    int sibCount = parent ? parent->childCount() : m_structureTree->topLevelItemCount();
                    int32_t arrOffset = getNodeOffsetValue(item);
                    for (int s = 0; s < sibCount; ++s) {
                        QTreeWidgetItem* sib = parent ? parent->child(s) : m_structureTree->topLevelItem(s);
                        if (sib == item || sib->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool() || isInlineArrayItem(sib))
                            continue;
                        int64_t rel = static_cast<int64_t>(getNodeOffsetValue(sib)) - static_cast<int64_t>(arrOffset);
                        if (rel >= 0 && rel < static_cast<int64_t>(arrSize)) {
                            candidates.push_back({sib, rel});
                        }
                    }
                }

                evaluateArrayMatch(false, item, arrBase, arrSize, arrStride, candidates, depth);
            }
        }

        for (int i = 0; i < item->childCount(); ++i) {
            scanArrays(item->child(i), depth + 1);
        }
    };

    for (int i = 0; i < m_structureTree->topLevelItemCount(); ++i) {
        scanArrays(m_structureTree->topLevelItem(i), 1);
    }

    if (matchedTemplate && matchedElemFieldAddr != 0) {
        // If this exact element address is already explicitly documented in the hierarchy, no dynamic fallback is needed
        QTreeWidgetItem* explicitNode = findItemForAddress(matchedElemFieldAddr, currentBaseAddress, snapshotMemory, rootArr);
        if (!explicitNode && selectedAddr != matchedElemFieldAddr) {
            explicitNode = findItemForAddress(selectedAddr, currentBaseAddress, snapshotMemory, rootArr);
        }
        if (explicitNode && explicitNode != matchedTemplate) {
            m_dynamicProjection = DynamicArrayProjection{};
            return;
        }

        m_dynamicProjection = DynamicArrayProjection{};
        m_dynamicProjection.isRootArray = matchedIsRoot;
        m_dynamicProjection.arrayItem = matchedArray;
        m_dynamicProjection.templateFieldItem = matchedTemplate;
        m_dynamicProjection.elementFieldAddr = matchedElemFieldAddr;
        m_dynamicProjection.offsetInArray = matchedOffsetInArray;

        // Precompute projected addresses for persistence across pointer hops
        std::function<void(QTreeWidgetItem*, uint32_t, int)> collectProjectedAddrs = [&](QTreeWidgetItem* ptrNode, uint32_t ptrAddr, int depth) {
            if (depth >= 16)
                return;
            auto valOpt = readMemoryDword(ptrAddr, snapshotMemory);
            if (!valOpt.has_value() || !isValidPointerForNode(valOpt.value(), ptrNode))
                return;
            uint32_t targetBase = m_manager->unnormalizeAddress(QString::number(valOpt.value(), 16));
            if (targetBase == 0)
                return;

            for (int c = 0; c < ptrNode->childCount(); ++c) {
                QTreeWidgetItem* child = ptrNode->child(c);
                int32_t cOff = child->data(2, Qt::UserRole).isValid() ? child->data(2, Qt::UserRole).toInt()
                                                                       : child->data(1, Qt::UserRole).toInt();
                uint32_t cAddr = targetBase + static_cast<uint32_t>(cOff);
                m_dynamicProjection.activeAddresses.push_back(cAddr);
                if (isPointerItem(child)) {
                    collectProjectedAddrs(child, cAddr, depth + 1);
                }
            }
        };
        collectProjectedAddrs(matchedTemplate, matchedElemFieldAddr, 0);
    } else {
        m_dynamicProjection = DynamicArrayProjection{};
    }
}

void StructureHierarchyWidget::clearDynamicArraySelection() { m_dynamicProjection = DynamicArrayProjection{}; }

bool StructureHierarchyWidget::collectDynamicArrayScopes(std::vector<Core::ScopeCandidate>& candidateScopes, uint32_t /*currentBaseAddress*/,
                                                         const std::vector<uint8_t>& snapshotMemory, bool /*rootArr*/) const {
    if (!m_manager || !m_dynamicProjection.templateFieldItem || m_dynamicProjection.elementFieldAddr == 0)
        return false;

    std::function<void(QTreeWidgetItem*, uint32_t, int)> collectDyn = [&](QTreeWidgetItem* ptrNode, uint32_t ptrAddr, int depth) {
        if (depth >= 216)
            return;
        auto valOpt = readMemoryDword(ptrAddr, snapshotMemory);
        if (!valOpt.has_value() || !isValidPointerForNode(valOpt.value(), ptrNode))
            return;

        uint32_t targetBase = m_manager->unnormalizeAddress(QString::number(valOpt.value(), 16));
        if (targetBase == 0)
            return;

        candidateScopes.push_back({ptrNode, targetBase, depth, false, 0, true});

        for (int c = 0; c < ptrNode->childCount(); ++c) {
            QTreeWidgetItem* child = ptrNode->child(c);
            if (!isPointerItem(child))
                continue;
            int32_t cOff = child->data(2, Qt::UserRole).isValid() ? child->data(2, Qt::UserRole).toInt()
                                                                   : child->data(1, Qt::UserRole).toInt();
            collectDyn(child, targetBase + static_cast<uint32_t>(cOff), depth + 1);
        }
    };

    collectDyn(m_dynamicProjection.templateFieldItem, m_dynamicProjection.elementFieldAddr, 200);
    return true;
}

std::optional<PointerPath> StructureHierarchyWidget::buildPathForDynamicScope(void* scopeIdentifier, int32_t finalOffset,
                                                                            uint32_t finalAddr, uint32_t currentBaseAddress,
                                                                            const std::vector<uint8_t>& /*snapshotMemory*/,
                                                                            bool rootArr) const {
    if (!m_dynamicProjection.templateFieldItem || (!m_dynamicProjection.isRootArray && !m_dynamicProjection.arrayItem) ||
        currentBaseAddress == 0)
        return std::nullopt;

    auto* matchedNode = static_cast<QTreeWidgetItem*>(scopeIdentifier);
    if (!matchedNode)
        return std::nullopt;

    // Verify matchedNode belongs to m_dynamicProjection.templateFieldItem's subtree
    std::vector<QTreeWidgetItem*> subLineage;
    bool inDynamicSubtree = false;
    for (QTreeWidgetItem* curr = matchedNode; curr != nullptr; curr = curr->parent()) {
        subLineage.push_back(curr);
        if (curr == m_dynamicProjection.templateFieldItem) {
            inDynamicSubtree = true;
            break;
        }
    }
    if (!inDynamicSubtree)
        return std::nullopt;
    std::reverse(subLineage.begin(), subLineage.end());

    PointerPath path;
    int32_t pendingOffset = 0;

    if (m_dynamicProjection.isRootArray) {
        if (rootArr) {
            path.baseAddress = currentBaseAddress + static_cast<uint32_t>(m_dynamicProjection.offsetInArray);
        } else {
            path.baseAddress = currentBaseAddress;
            path.offsets.push_back(m_dynamicProjection.offsetInArray);
        }
    } else {
        // Build prefix lineage down to m_dynamicProjection.arrayItem
        std::vector<QTreeWidgetItem*> prefixLineage;
        for (QTreeWidgetItem* curr = m_dynamicProjection.arrayItem; curr != nullptr; curr = curr->parent()) {
            prefixLineage.push_back(curr);
        }
        std::reverse(prefixLineage.begin(), prefixLineage.end());

        if (rootArr && !prefixLineage.empty()) {
            int32_t arrOff = prefixLineage[0]->data(2, Qt::UserRole).isValid() ? prefixLineage[0]->data(2, Qt::UserRole).toInt()
                                                                               : prefixLineage[0]->data(1, Qt::UserRole).toInt();
            path.baseAddress = currentBaseAddress + static_cast<uint32_t>(arrOff + m_dynamicProjection.offsetInArray);
            for (size_t i = 1; i < prefixLineage.size(); ++i) {
                int32_t off = prefixLineage[i]->data(2, Qt::UserRole).isValid() ? prefixLineage[i]->data(2, Qt::UserRole).toInt()
                                                                                : prefixLineage[i]->data(1, Qt::UserRole).toInt();
                if (isPointerItem(prefixLineage[i])) {
                    path.offsets.push_back(pendingOffset + off);
                    pendingOffset = 0;
                } else {
                    pendingOffset += off;
                }
            }
        } else {
            path.baseAddress = currentBaseAddress;
            for (auto* node : prefixLineage) {
                int32_t off = node->data(2, Qt::UserRole).isValid() ? node->data(2, Qt::UserRole).toInt()
                                                                    : node->data(1, Qt::UserRole).toInt();
                if (isPointerItem(node)) {
                    path.offsets.push_back(pendingOffset + off);
                    pendingOffset = 0;
                } else {
                    pendingOffset += off;
                }
            }
        }

        // Add the dynamic array element offset
        path.offsets.push_back(pendingOffset + m_dynamicProjection.offsetInArray);
    }

    // Add subLineage offsets after templateFieldItem
    for (size_t i = 1; i < subLineage.size(); ++i) {
        int32_t off = subLineage[i]->data(2, Qt::UserRole).isValid() ? subLineage[i]->data(2, Qt::UserRole).toInt()
                                                                     : subLineage[i]->data(1, Qt::UserRole).toInt();
        path.offsets.push_back(off);
    }

    path.offsets.push_back(finalOffset);
    path.finalAddress = finalAddr;
    return path;
}

void StructureHierarchyWidget::gatherHighlights(std::unordered_map<uint32_t, Widgets::MemoryViewerWidget::HighlightInfo>& highlights,
                                                std::vector<Widgets::MemoryViewerWidget::DefinedArrayInfo>& definedArrays,
                                                std::vector<uint32_t>& vtableSlotAddrs, uint32_t currentBaseAddress, bool rootArr,
                                                const std::vector<uint8_t>& snapshotMemory, const QString& headerComment) {
    if (!m_manager)
        return;

    QTreeWidgetItem* activeItem = m_structureTree->currentItem();

    std::function<void(QTreeWidgetItem*)> gather = [&](QTreeWidgetItem* item) {
        QVariant cachedVar = item->data(0, ROLE_CACHED_RESOLVED_ADDR);
        uint32_t resolved = cachedVar.isValid() ? cachedVar.toUInt()
                                                : resolveNodeAddress(item, currentBaseAddress, snapshotMemory, rootArr);
        QTreeWidgetItem* meta = getTwinItem(item);
        bool inlineArr = isInlineArrayItem(item);
        bool isPtr = isPointerItem(item);

        if (isPtr && item->childCount() > 0 && !isArrayItem(item)) {
            uint32_t derefBase = item->data(0, Qt::UserRole + 4).toUInt();
            if (derefBase != 0) {
                vtableSlotAddrs.push_back(derefBase);
            }
        }

        if (resolved != 0 && !inlineArr) {
            uint32_t nativeAddr = m_manager->unnormalizeAddress(QString::number(resolved, 16));
            Widgets::MemoryViewerWidget::HighlightInfo info;

            QString sizeTag = meta ? meta->text(META_COL_SIZE).trimmed() : "";
            if (sizeTag.isEmpty()) {
                sizeTag = item->text(0).trimmed();
            }

            uint32_t varSize = resolveVarSizeFromTag(sizeTag);

            info.name = item->text(0).trimmed();
            info.offset = meta ? meta->text(META_COL_OFFSET).trimmed() : "";
            info.label = info.name + " (" + info.offset + ")";
            info.startAddress = nativeAddr;
            info.size = varSize;
            info.isPointer = isPtr;
            info.isChildOfActive = (activeItem && (item == activeItem || item->parent() == activeItem));
            info.isProjected = false;

            // Resolve pointer mask following the 3 priority levels:
            // 1. Pointer-specific mask from node's size tag or description
            // 2. Header mask from the top-level structure declaration
            // 3. Fallback to full address (0xFFFFFFFF)
            if (info.isPointer) {
                uint32_t mask = extractMaskValueFromText(meta ? meta->text(META_COL_SIZE) : "");
                if (mask == 0) {
                    mask = extractMaskValueFromText(item->text(0));
                }
                if (mask == 0 && !headerComment.isEmpty()) {
                    mask = extractMaskValueFromText(headerComment);
                }
                info.pointerMask = (mask != 0) ? mask : 0xFFFFFFFF;
            }

            for (uint32_t b = 0; b < varSize; ++b) {
                highlights[nativeAddr + b] = info;
            }
        }

        // Identify defined array boundaries across the hierarchy
        QString desc = item->text(0).trimmed();
        uint32_t arraySize = 0;
        uint32_t arrayStride = 0;
        bool isArray = parseArrayDimensions(item, arraySize, arrayStride);

        if (isArray && arraySize > 0) {
            uint32_t targetBase = item->data(0, Qt::UserRole + 4).toUInt();
            if (targetBase == 0) {
                targetBase = resolved;
            }

            if (targetBase != 0) {
                Widgets::MemoryViewerWidget::DefinedArrayInfo arrInfo;
                arrInfo.name = desc;
                arrInfo.startAddress = targetBase;
                arrInfo.size = arraySize;
                arrInfo.stride = arrayStride;
                arrInfo.endAddress = targetBase + arraySize - 1;
                definedArrays.push_back(arrInfo);
            }
        }

        for (int i = 0; i < item->childCount(); ++i) {
            gather(item->child(i));
        }
    };

    for (int i = 0; i < m_structureTree->topLevelItemCount(); ++i) {
        gather(m_structureTree->topLevelItem(i));
    }

    // Project dynamic array element template highlights when inspecting an undocumented array element
    if (m_dynamicProjection.templateFieldItem != nullptr && m_dynamicProjection.elementFieldAddr != 0) {
        std::function<void(QTreeWidgetItem*, uint32_t, int)> gatherDynamic = [&](QTreeWidgetItem* tmplNode, uint32_t nodeAddr, int depth) {
            if (depth >= 16)
                return;
            QTreeWidgetItem* meta = getTwinItem(tmplNode);
            QString sizeTag = meta ? meta->text(META_COL_SIZE).trimmed() : "";
            if (sizeTag.isEmpty()) {
                sizeTag = tmplNode->text(0).trimmed();
            }

            uint32_t varSize = resolveVarSizeFromTag(sizeTag);
            uint32_t nativeAddr = m_manager->unnormalizeAddress(QString::number(nodeAddr, 16));
            if (nativeAddr != 0) {
                Widgets::MemoryViewerWidget::HighlightInfo info;
                info.name = tmplNode->text(0).trimmed();
                int32_t tOff = tmplNode->data(2, Qt::UserRole).isValid() ? tmplNode->data(2, Qt::UserRole).toInt()
                                                                          : tmplNode->data(1, Qt::UserRole).toInt();
                if (tmplNode == m_dynamicProjection.templateFieldItem) {
                    QString offHex = QString("%1").arg(std::abs(m_dynamicProjection.offsetInArray), 2, 16, QChar('0')).toUpper();
                    info.offset = "|0x" + offHex;
                } else {
                    QString offHex = QString("%1").arg(std::abs(tOff), 2, 16, QChar('0')).toUpper();
                    info.offset = (tOff < 0 ? "-0x" : "+0x") + offHex;
                }
                info.label = info.name + " (" + info.offset + ")";
                info.startAddress = nativeAddr;
                info.size = varSize;
                info.isPointer = isPointerItem(tmplNode);
                info.isChildOfActive = true;
                info.isProjected = true;

                if (info.isPointer) {
                    uint32_t mask = extractMaskValueFromText(meta ? meta->text(META_COL_SIZE) : "");
                    if (mask == 0) {
                        mask = extractMaskValueFromText(tmplNode->text(0));
                    }
                    if (mask == 0 && !headerComment.isEmpty()) {
                        mask = extractMaskValueFromText(headerComment);
                    }
                    info.pointerMask = (mask != 0) ? mask : 0xFFFFFFFF;
                }

                for (uint32_t b = 0; b < varSize; ++b) {
                    // Never overwrite concrete documented highlights with projected template highlights
                    auto existingIt = highlights.find(nativeAddr + b);
                    if (existingIt == highlights.end() || existingIt->second.isProjected) {
                        highlights[nativeAddr + b] = info;
                    }
                }
            }

            if (isPointerItem(tmplNode) && tmplNode->childCount() > 0) {
                auto valOpt = readMemoryDword(nodeAddr, snapshotMemory);
                if (valOpt.has_value() && isValidPointerForNode(valOpt.value(), tmplNode)) {
                    uint32_t nextBase = m_manager->unnormalizeAddress(QString::number(valOpt.value(), 16));
                    if (nextBase != 0) {
                        vtableSlotAddrs.push_back(nextBase);
                        for (int c = 0; c < tmplNode->childCount(); ++c) {
                            QTreeWidgetItem* child = tmplNode->child(c);
                            int32_t cOff = child->data(2, Qt::UserRole).isValid() ? child->data(2, Qt::UserRole).toInt()
                                                                                   : child->data(1, Qt::UserRole).toInt();
                            gatherDynamic(child, nextBase + static_cast<uint32_t>(cOff), depth + 1);
                        }
                    }
                }
            }
        };

        gatherDynamic(m_dynamicProjection.templateFieldItem, m_dynamicProjection.elementFieldAddr, 0);
    }
}

void StructureHierarchyWidget::updateOffsetPreview(uint32_t selectedAddr, const ScopeMatch& match, const QString& headerComment) {
    if (selectedAddr == 0) {
        m_offsetPreviewLabel->setText("Select an address in Memory Viewer to calculate relative offset.");
        return;
    }

    if (match.isValid) {
        QString scopeName;
        auto* node = static_cast<QTreeWidgetItem*>(match.scopeIdentifier);
        if (node) {
            QTreeWidgetItem* hierItem = (node->treeWidget() == m_metadataTree) ? getTwinItem(node) : node;
            QTreeWidgetItem* metaItem = (node->treeWidget() == m_metadataTree) ? node : getTwinItem(node);
            QString offStr = metaItem ? metaItem->text(META_COL_OFFSET) : "";
            scopeName = (hierItem ? hierItem->text(0) : "") + " (" + offStr + ")";
        } else if (match.isArrayScope) {
            scopeName = headerComment.isEmpty() ? "Root Array" : headerComment.trimmed();
        } else {
            scopeName = "Root Base Pointer";
        }

        QString sign = (match.offset < 0) ? "-" : "+";
        QString offsetHex = QString("%1").arg(std::abs(match.offset), 2, 16, QChar('0')).toUpper();

        QString prefix = match.isArrayScope ? "|" : sign;
        QString offsetDisplay = prefix + (match.isArrayScope && match.offset < 0 ? "-" : "") + "0x" + offsetHex;
        m_offsetPreviewLabel->setText(QString("Selected: 0x%1 | Scope: %2 | Calculated Offset: %3")
                                          .arg(QString::number(selectedAddr, 16).toUpper())
                                          .arg(scopeName)
                                          .arg(offsetDisplay));
    } else {
        m_offsetPreviewLabel->setText(
            QString("Selected: 0x%1 | Out of range of known structure scopes.").arg(QString::number(selectedAddr, 16).toUpper()));
    }
}

void StructureHierarchyWidget::insertNodeInScope(QTreeWidgetItem* parentScope, int32_t offset, const QString& description,
                                                 bool isArrayElement) {
    QTreeWidgetItem* hierParent = parentScope ? ((parentScope->treeWidget() == m_metadataTree) ? getTwinItem(parentScope) : parentScope) : nullptr;

    // Always define nested nodes at the top-level array template so changes propagate across all consuming entries
    if (hierParent) {
        if (hierParent->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool()) {
            if (auto* srcTmpl = getTemplateSourceItem(hierParent)) {
                hierParent = srcTmpl;
            }
        }
        if (auto* consumedTmpl = getConsumedTemplateItem(hierParent)) {
            hierParent = consumedTmpl;
        }
    }

    QTreeWidgetItem* metaParent = hierParent ? getTwinItem(hierParent) : nullptr;

    QTreeWidget* tree = m_structureTree;
    int childCount = hierParent ? hierParent->childCount() : tree->topLevelItemCount();

    // If a non-inherited child already exists at this exact offset in the target scope, update it in-place
    for (int i = 0; i < childCount; ++i) {
        QTreeWidgetItem* existing = hierParent ? hierParent->child(i) : tree->topLevelItem(i);
        if (existing->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
            continue;
        int32_t existingOffset = existing->data(2, Qt::UserRole).isValid() ? existing->data(2, Qt::UserRole).toInt()
                                                                           : existing->data(1, Qt::UserRole).toInt();
        bool existingIsArrElem = existing->data(2, Qt::UserRole + 3).isValid() ? existing->data(2, Qt::UserRole + 3).toBool()
                                                                               : existing->data(1, Qt::UserRole + 3).toBool();
        if (existingOffset == offset && existingIsArrElem == isArrayElement) {
            updateNodeDescription(existing, description);
            tree->setCurrentItem(existing);
            return;
        }
    }

    int insertIndex = childCount;
    for (int i = 0; i < childCount; ++i) {
        QTreeWidgetItem* existing = hierParent ? hierParent->child(i) : tree->topLevelItem(i);
        if (existing->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool())
            continue;
        int32_t existingOffset = existing->data(2, Qt::UserRole).isValid() ? existing->data(2, Qt::UserRole).toInt()
                                                                           : existing->data(1, Qt::UserRole).toInt();
        if (existingOffset > offset) {
            insertIndex = i;
            break;
        }
    }

    QString sizeStr;
    QString cleanDesc;
    parseSizeAndDescription(description, sizeStr, cleanDesc);

    auto* leftItem = new QTreeWidgetItem();
    leftItem->setText(0, cleanDesc);
    leftItem->setData(0, ROLE_LAST_VALID_NAME, cleanDesc);
    leftItem->setFlags(leftItem->flags() | Qt::ItemIsEditable);

    auto* rightItem = new QTreeWidgetItem();
    rightItem->setText(META_COL_SIZE, sizeStr);

    QString sign = (offset < 0) ? "-" : "";
    QString offsetHex = QString("%1").arg(std::abs(offset), 2, 16, QChar('0')).toUpper();

    bool parentIsArrayElem = hierParent && (hierParent->data(2, Qt::UserRole + 3).isValid()
                                                ? hierParent->data(2, Qt::UserRole + 3).toBool()
                                                : hierParent->data(1, Qt::UserRole + 3).toBool());

    // Standardized array offset display (|0x.. without redundant '+')
    QString displayOffset;
    if (isArrayElement) {
        displayOffset = "|" + sign + "0x" + offsetHex;
    } else if (parentIsArrayElem) {
        displayOffset = "|+" + sign + "0x" + offsetHex;
    } else {
        displayOffset = (offset < 0 ? "-0x" : "+0x") + offsetHex;
    }

    rightItem->setText(META_COL_OFFSET, displayOffset);

    setTwinItems(leftItem, rightItem);

    leftItem->setData(1, Qt::UserRole, offset);
    leftItem->setData(2, Qt::UserRole, offset);
    leftItem->setData(1, Qt::UserRole + 1, "="); // Default delimiter
    leftItem->setData(2, Qt::UserRole + 1, "=");
    leftItem->setData(1, Qt::UserRole + 3, isArrayElement);
    leftItem->setData(2, Qt::UserRole + 3, isArrayElement);

    rightItem->setData(1, Qt::UserRole, offset);
    rightItem->setData(2, Qt::UserRole, offset);
    rightItem->setData(1, Qt::UserRole + 1, "=");
    rightItem->setData(2, Qt::UserRole + 1, "=");
    rightItem->setData(1, Qt::UserRole + 3, isArrayElement);
    rightItem->setData(2, Qt::UserRole + 3, isArrayElement);

    if (hierParent) {
        hierParent->insertChild(insertIndex, leftItem);
        hierParent->setExpanded(true);
        if (metaParent) {
            metaParent->insertChild(insertIndex, rightItem);
            metaParent->setExpanded(true);
        }
    } else {
        tree->insertTopLevelItem(insertIndex, leftItem);
        m_metadataTree->insertTopLevelItem(insertIndex, rightItem);
    }

    tree->setCurrentItem(leftItem);
}

void StructureHierarchyWidget::updateNodeDescription(QTreeWidgetItem* item, const QString& description) {
    if (!item)
        return;

    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (hierItem && hierItem->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool()) {
        if (auto* srcTmpl = getTemplateSourceItem(hierItem)) {
            hierItem = srcTmpl;
        }
    }
    QTreeWidgetItem* metaItem = hierItem ? getTwinItem(hierItem) : nullptr;

    QString sizeStr;
    QString cleanDesc;
    parseSizeAndDescription(description, sizeStr, cleanDesc);

    if (hierItem) {
        hierItem->setText(0, cleanDesc);
        hierItem->setData(0, ROLE_LAST_VALID_NAME, cleanDesc);
    }
    if (metaItem) {
        metaItem->setText(META_COL_SIZE, sizeStr);
    }
}

void StructureHierarchyWidget::removeDocumentationAtAddress(uint32_t address, uint32_t currentBaseAddress,
                                                            const std::vector<uint8_t>& snapshotMemory, bool rootArr) {
    if (!m_manager || address == 0)
        return;

    QTreeWidgetItem* targetItem = findItemForAddress(address, currentBaseAddress, snapshotMemory, rootArr);
    if (targetItem && targetItem->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool()) {
        emit statusMessageRequested("Inherited from array template — edit or remove under the [Array] template node.");
        return;
    }

    if (targetItem) {
        QTreeWidgetItem* meta = getTwinItem(targetItem);
        delete targetItem;
        if (meta) {
            delete meta;
        }
        emit treeDataChanged();
    }
}

QString StructureHierarchyWidget::generateCodeNoteFromTree(bool useUnicode, bool indentDesc, const QString& headerComment) const {
    std::function<std::vector<std::shared_ptr<CodeNoteNode>>(QTreeWidgetItem*)> treeToNodes = [&](QTreeWidgetItem* parent) {
        std::vector<std::shared_ptr<CodeNoteNode>> nodes;
        int count = parent ? parent->childCount() : m_structureTree->topLevelItemCount();

        for (int i = 0; i < count; ++i) {
            QTreeWidgetItem* item = parent ? parent->child(i) : m_structureTree->topLevelItem(i);
            if (item->data(0, ROLE_IS_TEMPLATE_INHERITED).toBool()) {
                continue;
            }
            int32_t offset = item->data(2, Qt::UserRole).isValid() ? item->data(2, Qt::UserRole).toInt() : item->data(1, Qt::UserRole).toInt();
            QString offsetHex = QString("%1").arg(std::abs(offset), 2, 16, QChar('0')).toLower();
            QString delimiter = item->data(2, Qt::UserRole + 1).isValid() ? item->data(2, Qt::UserRole + 1).toString()
                                                                           : item->data(1, Qt::UserRole + 1).toString();
            if (delimiter.isEmpty())
                delimiter = "=";

            bool isArrayElem = item->data(2, Qt::UserRole + 3).isValid() ? item->data(2, Qt::UserRole + 3).toBool()
                                                                         : item->data(1, Qt::UserRole + 3).toBool();
            bool parentIsArrayElem = parent && (parent->data(2, Qt::UserRole + 3).isValid()
                                                    ? parent->data(2, Qt::UserRole + 3).toBool()
                                                    : parent->data(1, Qt::UserRole + 3).toBool());

            QString offsetStr;
            if (isArrayElem) {
                offsetStr = "|" + (offset < 0 ? QString("-") : QString("")) + "0x" + offsetHex;
            } else if (parentIsArrayElem) {
                offsetStr = "|+" + (offset < 0 ? QString("-") : QString("")) + "0x" + offsetHex;
            } else {
                offsetStr = (offset < 0 ? QString("-") : QString("+")) + "0x" + offsetHex;
            }

            QTreeWidgetItem* meta = getTwinItem(item);
            QString sizeStr = meta ? meta->text(META_COL_SIZE).trimmed() : "";
            QString descStr = item->text(0).trimmed();

            // Seamlessly wrap in brackets for RetroAchievements QA/CR standards compliance
            QString sizeWithBrackets;
            if (!sizeStr.isEmpty()) {
                sizeWithBrackets = sizeStr.startsWith('[') ? sizeStr : ("[" + sizeStr + "]");
            }

            QString fullDesc;
            if (!sizeWithBrackets.isEmpty() && !descStr.isEmpty()) {
                fullDesc = sizeWithBrackets + " " + descStr;
            } else if (!sizeWithBrackets.isEmpty()) {
                fullDesc = sizeWithBrackets;
            } else {
                fullDesc = descStr;
            }

            auto node = std::make_shared<CodeNoteNode>();
            node->content = offsetStr + delimiter + fullDesc;

            QStringList valueNotes = item->data(0, Qt::UserRole + 2).toStringList();
            for (const auto& vNote : valueNotes) {
                auto noteChild = std::make_shared<CodeNoteNode>();
                noteChild->content = vNote;
                node->children.push_back(noteChild);
            }

            auto subChildren = treeToNodes(item);
            for (const auto& sub : subChildren) {
                node->children.push_back(sub);
            }

            nodes.push_back(node);
        }
        return nodes;
    };

    auto rootNodes = treeToNodes(nullptr);
    QString delimiter = DataModels::GlobalSettings::codeNoteSuffix;
    bool autoPopulate = DataModels::GlobalSettings::codeNoteAutoPopulatePointers;
    QString ptrTemplate = m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer";
    QString indentPrefix = DataModels::GlobalSettings::codeNotePrefix;

    return CodeNoteHierarchyEngine::rebuildTextFromTree(rootNodes, 0, useUnicode, indentDesc, headerComment, {}, 0, delimiter, autoPopulate,
                                                        ptrTemplate, indentPrefix);
}

QString StructureHierarchyWidget::generateCodeNoteFromTree(const QString& style, bool indentDesc, const QString& headerComment) const {
    bool useUnicode = style.startsWith("Unicode Tree", Qt::CaseInsensitive);
    return generateCodeNoteFromTree(useUnicode, indentDesc, headerComment);
}

std::optional<PointerPath> StructureHierarchyWidget::getPathForTreeItem(QTreeWidgetItem* item, uint32_t currentBaseAddress,
                                                                        const std::vector<uint8_t>& snapshotMemory, bool rootArr) const {
    if (!item || currentBaseAddress == 0)
        return std::nullopt;

    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (!hierItem)
        return std::nullopt;

    std::vector<QTreeWidgetItem*> lineage;
    for (QTreeWidgetItem* curr = hierItem; curr != nullptr; curr = curr->parent()) {
        lineage.push_back(curr);
    }
    std::reverse(lineage.begin(), lineage.end());

    PointerPath path;
    int32_t pendingOffset = 0;

    // In static array structures, the top-level element offset represents a direct offset in static RAM,
    // not an additional indirect pointer chain level.
    if (rootArr && !lineage.empty()) {
        int32_t elemOffset = lineage[0]->data(2, Qt::UserRole).isValid() ? lineage[0]->data(2, Qt::UserRole).toInt()
                                                                         : lineage[0]->data(1, Qt::UserRole).toInt();
        path.baseAddress = currentBaseAddress + static_cast<uint32_t>(elemOffset);

        // Append offsets within the pointed instance
        for (size_t i = 1; i < lineage.size(); ++i) {
            int32_t off = lineage[i]->data(2, Qt::UserRole).isValid() ? lineage[i]->data(2, Qt::UserRole).toInt()
                                                                      : lineage[i]->data(1, Qt::UserRole).toInt();
            bool isLast = (i == lineage.size() - 1);
            if (!isLast && !isPointerItem(lineage[i])) {
                pendingOffset += off;
            } else {
                path.offsets.push_back(pendingOffset + off);
                pendingOffset = 0;
            }
        }

        // If the element itself is selected, target offset is 0
        if (path.offsets.empty()) {
            path.offsets.push_back(0);
        }
    } else {
        path.baseAddress = currentBaseAddress;
        for (size_t i = 0; i < lineage.size(); ++i) {
            auto* node = lineage[i];
            int32_t off = node->data(2, Qt::UserRole).isValid() ? node->data(2, Qt::UserRole).toInt()
                                                                : node->data(1, Qt::UserRole).toInt();
            bool isLast = (i == lineage.size() - 1);
            if (!isLast && !isPointerItem(node)) {
                pendingOffset += off;
            } else {
                path.offsets.push_back(pendingOffset + off);
                pendingOffset = 0;
            }
        }
    }

    path.finalAddress = const_cast<StructureHierarchyWidget*>(this)->resolveNodeAddress(hierItem, currentBaseAddress, snapshotMemory, rootArr);
    return path;
}

QString StructureHierarchyWidget::formatRetroAchievementsTrigger(QTreeWidgetItem* item, uint32_t currentBaseAddress, bool rootArr,
                                                                 const QString& headerComment) const {
    if (!item || currentBaseAddress == 0 || !m_manager)
        return QString();

    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (!hierItem)
        return QString();

    std::vector<QTreeWidgetItem*> lineage;
    for (QTreeWidgetItem* curr = hierItem; curr != nullptr; curr = curr->parent()) {
        lineage.push_back(curr);
    }
    std::reverse(lineage.begin(), lineage.end());

    QString sizePrefix = "X";
    QString defaultPointerMask = "";
    QString raPrefix = m_manager->getRetroAchievementsPrefix();
    QString emuName = m_manager->getEmulatorName();

    if (raPrefix == "W" || raPrefix == "D" || raPrefix == "O") {
        sizePrefix = "W";
    } else if (raPrefix == "G") {
        sizePrefix = "G";
        defaultPointerMask = "&536870911"; // 0x1FFFFFFF mask
    } else if (emuName.contains("PPSSPP", Qt::CaseInsensitive)) {
        sizePrefix = "X";
        defaultPointerMask = "&33554431"; // 0x01FFFFFF mask
    }

    bool isPs2 = (raPrefix == "X" && emuName.contains("PCSX2", Qt::CaseInsensitive));

    auto extractMaskFromText = [](const QString& text) -> QString {
        static const QRegularExpression maskRx(R"(\&\s*(?:0x([0-9a-fA-F]+)|(\d+)))");
        auto match = maskRx.match(text);
        if (match.hasMatch()) {
            if (!match.captured(1).isEmpty()) {
                bool ok = false;
                uint32_t val = match.captured(1).toUInt(&ok, 16);
                if (ok)
                    return QString("&%1").arg(val);
            } else if (!match.captured(2).isEmpty()) {
                return QString("&%1").arg(match.captured(2));
            }
        }
        return "";
    };

    bool rootIsPointer = false;
    if (!rootArr) {
        QString cleanHeader = headerComment.trimmed();
        rootIsPointer = cleanHeader.contains("Pointer", Qt::CaseInsensitive);
    }

    uint32_t currentStaticAddr = currentBaseAddress;
    bool isStatic = !rootIsPointer;

    struct StepInfo {
        bool isIndirect = true;
        uint32_t value = 0;
        QString mask = "";
    };
    std::vector<StepInfo> steps;

    if (rootIsPointer) {
        QString mask = extractMaskFromText(headerComment);
        if (mask.isEmpty()) {
            if (isPs2 && m_manager->isAttached()) {
                auto [normAddr, _] = m_manager->normalizeAddressForRead(currentBaseAddress);
                auto dwordOpt = m_manager->readUInt32(normAddr);
                if (dwordOpt.has_value() && (dwordOpt.value() >> 28) == 0x2) {
                    mask = "&536870911";
                }
            } else {
                mask = defaultPointerMask;
            }
        }
        steps.push_back({true, currentBaseAddress, mask});
    }

    uint32_t accumulatedOffset = 0;

    for (size_t i = 0; i < lineage.size(); ++i) {
        QTreeWidgetItem* node = lineage[i];
        QTreeWidgetItem* meta = getTwinItem(node);
        int32_t offset = node->data(2, Qt::UserRole).isValid() ? node->data(2, Qt::UserRole).toInt() : node->data(1, Qt::UserRole).toInt();
        bool isPtr = isPointerItem(node);
        bool isLast = (i == lineage.size() - 1);

        if (isStatic) {
            currentStaticAddr += static_cast<uint32_t>(offset);
            if (isPtr) {
                QString mask = extractMaskFromText(meta ? meta->text(META_COL_SIZE) : "");
                if (mask.isEmpty()) {
                    mask = extractMaskFromText(node->text(0));
                }
                if (mask.isEmpty()) {
                    if (isPs2 && m_manager->isAttached()) {
                        auto [normAddr, _] = m_manager->normalizeAddressForRead(currentStaticAddr);
                        auto dwordOpt = m_manager->readUInt32(normAddr);
                        if (dwordOpt.has_value() && (dwordOpt.value() >> 28) == 0x2) {
                            mask = "&536870911";
                        }
                    } else {
                        mask = defaultPointerMask;
                    }
                }
                steps.push_back({true, currentStaticAddr, mask});
                isStatic = false;
                accumulatedOffset = 0;
            }
        } else {
            accumulatedOffset += static_cast<uint32_t>(offset);
            if (isPtr && !isLast) {
                QString mask = extractMaskFromText(meta ? meta->text(META_COL_SIZE) : "");
                if (mask.isEmpty()) {
                    mask = extractMaskFromText(node->text(0));
                }
                if (mask.isEmpty()) {
                    if (isPs2 && m_manager->isAttached()) {
                        uint32_t nodeAddr =
                            const_cast<StructureHierarchyWidget*>(this)->resolveNodeAddress(node, currentBaseAddress, {}, rootArr);
                        if (nodeAddr != 0) {
                            auto [normAddr, _] = m_manager->normalizeAddressForRead(nodeAddr);
                            auto dwordOpt = m_manager->readUInt32(normAddr);
                            if (dwordOpt.has_value() && (dwordOpt.value() >> 28) == 0x2) {
                                mask = "&536870911";
                            }
                        }
                    } else {
                        mask = defaultPointerMask;
                    }
                }
                steps.push_back({true, accumulatedOffset, mask});
                accumulatedOffset = 0;
            }
        }
    }

    auto resolveFinalOperandPrefix = [&](QTreeWidgetItem* leafNode) -> QString {
        if (!leafNode)
            return "0x" + sizePrefix;
        QTreeWidgetItem* metaLeaf = getTwinItem(leafNode);
        QString tag = metaLeaf ? metaLeaf->text(META_COL_SIZE).trimmed().toLower() : "";
        if (tag.isEmpty())
            return "0x" + sizePrefix;

        if (tag == "8-bit" || tag == "8bit" || tag == "byte")
            return "0xH";
        if (tag == "16-bit" || tag == "16bit" || tag == "short")
            return "0x";
        if (tag == "24-bit" || tag == "24bit")
            return "0xW";
        if (tag == "32-bit" || tag == "32bit" || tag == "dword" || tag.contains("pointer"))
            return "0xX";
        if (tag == "16-bit be")
            return "0xI";
        if (tag == "24-bit be")
            return "0xJ";
        if (tag == "32-bit be")
            return "0xG";
        if (tag == "float")
            return "fF";
        if (tag == "float be")
            return "fB";
        if (tag == "double32")
            return "fH";
        if (tag == "double32 be")
            return "fI";
        if (tag == "mbf32")
            return "fM";
        if (tag == "mbf32 le")
            return "fL";
        if (tag == "bit0")
            return "0xM";
        if (tag == "bit1")
            return "0xN";
        if (tag == "bit2")
            return "0xO";
        if (tag == "bit3")
            return "0xP";
        if (tag == "bit4")
            return "0xQ";
        if (tag == "bit5")
            return "0xR";
        if (tag == "bit6")
            return "0xS";
        if (tag == "bit7")
            return "0xT";
        if (tag == "lower4")
            return "0xL";
        if (tag == "upper4")
            return "0xU";
        if (tag == "bitcount")
            return "0xK";
        return "0x" + sizePrefix;
    };

    QString finalOpPrefix = resolveFinalOperandPrefix(lineage.back());

    // Case 1: Pure static memory variable with no pointer dereferencing involved
    if (isStatic && steps.empty()) {
        QString norm = m_manager->formatDisplayAddress(currentStaticAddr);
        return QString("%1%2=1").arg(finalOpPrefix, norm.rightJustified(8, '0').toLower());
    }

    // Case 2 & 3: Pointer chain with one or more indirect hops
    QString sb;
    for (size_t i = 0; i < steps.size(); ++i) {
        const auto& step = steps[i];
        QString addrStr = (i == 0) ? m_manager->formatDisplayAddress(step.value).rightJustified(8, '0').toLower()
                                   : QString("%1").arg(step.value, 8, 16, QChar('0')).toLower();

        if (i == 0) {
            sb.append(QString("I:0x%1%2%3").arg(sizePrefix, addrStr, step.mask));
        } else {
            sb.append(QString("_I:0x%1%2%3").arg(sizePrefix, addrStr, step.mask));
        }
    }

    if (accumulatedOffset != 0 || lineage.back()->childCount() == 0) {
        QString offStr = QString("%1").arg(accumulatedOffset, 8, 16, QChar('0')).toLower();
        sb.append(QString("_%1%2=1").arg(finalOpPrefix, offStr));
    }

    return sb;
}

// Double-clicking a tree item is reserved for inline renaming (handled by Qt's DoubleClicked edit trigger on column 0).
void StructureHierarchyWidget::onTreeItemDoubleClicked(QTreeWidgetItem* item, int column) {
    Q_UNUSED(item);
    Q_UNUSED(column);
}

void StructureHierarchyWidget::openSizeDropdown(QTreeWidgetItem* item, const QPoint& globalPos) {
    if (!item)
        return;

    QTreeWidgetItem* metaItem = (item->treeWidget() == m_metadataTree) ? item : getTwinItem(item);
    if (!metaItem)
        return;

    QString currentSize = metaItem->text(META_COL_SIZE).trimmed();

    QMenu menu(this);
    menu.setObjectName("sizeDropdownMenu");

    auto applyChoiceToSelection = [this](const QString& type) {
        // Apply selected size across selection, safely skipping pointer and array nodes
        QList<QTreeWidgetItem*> selected = m_structureTree->selectedItems();
        if (selected.isEmpty()) {
            if (auto* cur = m_structureTree->currentItem()) {
                selected.append(cur);
            }
        }

        int eligibleCount = 0;
        for (auto* itm : selected) {
            if (!isPointerItem(itm) && !isArrayItem(itm) && !isInlineArrayItem(itm)) {
                eligibleCount++;
            }
        }
        if (eligibleCount == 0)
            return;

        emit aboutToMutateTree("Change Size");
        int updatedCount = 0;
        for (auto* itm : selected) {
            if (!isPointerItem(itm) && !isArrayItem(itm) && !isInlineArrayItem(itm)) {
                QTreeWidgetItem* target = isTemplateInheritedItem(itm) ? getTemplateSourceItem(itm) : itm;
                if (target) {
                    applySizeToItem(target, type);
                    updatedCount++;
                }
            }
        }

        if (updatedCount > 0) {
            emit treeDataChanged();
        }
    };

    for (const auto& type : StandardRATypes) {
        QAction* act = menu.addAction(type);
        act->setCheckable(true);
        if (type.compare(currentSize, Qt::CaseInsensitive) == 0) {
            act->setChecked(true);
        }
        connect(act, &QAction::triggered, this, [applyChoiceToSelection, type]() { applyChoiceToSelection(type); });
    }

    menu.addSeparator();
    QMenu* bitMenu = menu.addMenu("Bitfields / Nibbles");
    for (const auto& bt : BitfieldRATypes) {
        QAction* act = bitMenu->addAction(bt);
        act->setCheckable(true);
        if (bt.compare(currentSize, Qt::CaseInsensitive) == 0) {
            act->setChecked(true);
        }
        connect(act, &QAction::triggered, this, [applyChoiceToSelection, bt]() { applyChoiceToSelection(bt); });
    }

    menu.exec(globalPos);
}

void StructureHierarchyWidget::openOffsetEditPopup(QTreeWidgetItem* item) {
    if (!item)
        return;
    QTreeWidgetItem* hierItem = (item->treeWidget() == m_metadataTree) ? getTwinItem(item) : item;
    if (!hierItem)
        return;

    QList<QTreeWidgetItem*> selected = selectedItemsInOrder();
    if (!selected.contains(hierItem)) {
        selected.clear();
        selected.append(hierItem);
    }

    QList<QTreeWidgetItem*> targets;
    bool skippedInherited = false;
    for (auto* itm : selected) {
        if (isTemplateInheritedItem(itm)) {
            skippedInherited = true;
            continue;
        }
        targets.append(itm);
    }

    if (targets.isEmpty()) {
        if (skippedInherited) {
            emit statusMessageRequested("Inherited from array template — edit offset under the template node.");
        }
        return;
    }

    QTreeWidgetItem* refItem = targets.contains(hierItem) ? hierItem : targets.first();
    int32_t curOff = getNodeOffsetValue(refItem);
    QString initHex = "0x" + QString("%1").arg(std::abs(curOff), 2, 16, QChar('0')).toUpper();
    if (curOff < 0)
        initHex = "-" + initHex;

    EditOffsetDialog dialog(targets.size(), initHex, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString clean = dialog.getOffsetText();
    bool isNeg = clean.startsWith('-');
    if (clean.startsWith('-') || clean.startsWith('+'))
        clean = clean.mid(1);
    if (clean.startsWith("0x", Qt::CaseInsensitive))
        clean = clean.mid(2);

    bool parseOk = false;
    uint32_t absVal = clean.toUInt(&parseOk, 16);
    if (!parseOk) {
        QMessageBox::warning(this, "Invalid Offset", "Invalid offset format. Enter hexadecimal characters (0-9, A-F).");
        return;
    }

    int32_t newOff = isNeg ? -static_cast<int32_t>(absVal) : static_cast<int32_t>(absVal);

    bool anyDifferent = false;
    for (auto* target : targets) {
        if (getNodeOffsetValue(target) != newOff) {
            anyDifferent = true;
            break;
        }
    }
    if (!anyDifferent)
        return;

    // Check for sibling offset collisions
    if (targets.size() == 1) {
        QTreeWidgetItem* single = targets.first();
        bool isArrElem = single->data(2, Qt::UserRole + 3).isValid() ? single->data(2, Qt::UserRole + 3).toBool()
                                                                     : single->data(1, Qt::UserRole + 3).toBool();
        QTreeWidgetItem* parent = single->parent();
        int sibCount = parent ? parent->childCount() : m_structureTree->topLevelItemCount();
        for (int i = 0; i < sibCount; ++i) {
            QTreeWidgetItem* sib = parent ? parent->child(i) : m_structureTree->topLevelItem(i);
            if (sib == single || isTemplateInheritedItem(sib))
                continue;
            bool sibArrElem = sib->data(2, Qt::UserRole + 3).isValid() ? sib->data(2, Qt::UserRole + 3).toBool()
                                                                       : sib->data(1, Qt::UserRole + 3).toBool();
            if (getNodeOffsetValue(sib) == newOff && sibArrElem == isArrElem) {
                QMessageBox::warning(this, "Offset Collision",
                                     QString("Offset %10x%2 already exists in parent scope.")
                                         .arg(newOff < 0 ? "-" : "+", QString("%1").arg(std::abs(newOff), 2, 16, QChar('0')).toUpper()));
                return;
            }
        }
    }

    emit aboutToMutateTree(targets.size() > 1 ? "Edit Offsets" : "Edit Offset");

    QString hexDigits = QString("%1").arg(std::abs(newOff), 2, 16, QChar('0')).toUpper();
    for (auto* target : targets) {
        bool isArrElem = target->data(2, Qt::UserRole + 3).isValid() ? target->data(2, Qt::UserRole + 3).toBool()
                                                                     : target->data(1, Qt::UserRole + 3).toBool();
        QTreeWidgetItem* parent = target->parent();
        bool parentIsArrElem = parent && (parent->data(2, Qt::UserRole + 3).isValid() ? parent->data(2, Qt::UserRole + 3).toBool()
                                                                                      : parent->data(1, Qt::UserRole + 3).toBool());
        QString displayOff;
        if (isArrElem) {
            displayOff = "|" + QString(newOff < 0 ? "-" : "") + "0x" + hexDigits;
        } else if (parentIsArrElem) {
            displayOff = "|+" + QString(newOff < 0 ? "-" : "") + "0x" + hexDigits;
        } else {
            displayOff = QString(newOff < 0 ? "-0x" : "+0x") + hexDigits;
        }

        target->setData(1, Qt::UserRole, newOff);
        target->setData(2, Qt::UserRole, newOff);
        if (QTreeWidgetItem* meta = getTwinItem(target)) {
            meta->setText(META_COL_OFFSET, displayOff);
            meta->setData(1, Qt::UserRole, newOff);
            meta->setData(2, Qt::UserRole, newOff);
        }
    }

    emit treeDataChanged();
    if (targets.size() > 1) {
        emit statusMessageRequested(QString("Updated offset to %10x%2 for %3 entries.")
                                        .arg(newOff < 0 ? "-" : "+", hexDigits)
                                        .arg(targets.size()));
    }
}

void StructureHierarchyWidget::setHexMode(bool enabled) {
    m_hexMode = enabled;
    if (m_hexModeCheck && m_hexModeCheck->isChecked() != enabled) {
        m_hexModeCheck->blockSignals(true);
        m_hexModeCheck->setChecked(enabled);
        m_hexModeCheck->blockSignals(false);
    }
}

bool StructureHierarchyWidget::isHexMode() const { return m_hexMode; }

void StructureHierarchyWidget::setUndoRedoState(bool canUndo, bool canRedo) {
    m_canUndo = canUndo;
    m_canRedo = canRedo;
}

void StructureHierarchyWidget::updateActionButtonStates(bool hasEntry, bool hasViewerAddr) {
    QList<QTreeWidgetItem*> selected = selectedItemsInOrder();
    QTreeWidgetItem* cur = currentItem();
    bool hasSel = (cur != nullptr);

    bool canRemoveAny = false;
    for (auto* itm : selected) {
        if (!isTemplateInheritedItem(itm)) {
            canRemoveAny = true;
            break;
        }
    }

    bool canEditDesc = false;
    for (auto* itm : selected) {
        if (!isPointerItem(itm) && (itm->childCount() == 0 || isInlineArrayItem(itm))) {
            canEditDesc = true;
            break;
        }
    }
    bool canFollow = hasSel || hasViewerAddr;

    m_addVariableBtn->setEnabled(hasEntry && hasViewerAddr);
    m_addPointerBtn->setEnabled(hasEntry && hasViewerAddr);
    m_followPointerBtn->setEnabled(canFollow);
    m_descriptionsBtn->setEnabled(canEditDesc);
    m_removeNodeBtn->setEnabled(canRemoveAny);
}

QString StructureHierarchyWidget::formatReadOnlyValue(uint32_t rawDword, uint32_t resolvedAddr, const QString& sizeTag, bool isPtr,
                                                      const std::vector<uint8_t>& snapshotMemory) const {
    if (isPtr) {
        return QString("->%1").arg(rawDword, 8, 16, QChar('0')).toUpper();
    }

    QString tag = sizeTag.trimmed().toLower();
    if (tag.contains("float")) {
        if (m_hexMode) {
            return "0x" + QString("%1").arg(rawDword, 8, 16, QChar('0')).toUpper();
        }
        uint32_t fRaw = rawDword;
        if (tag.contains("be") && m_manager && m_manager->getRetroAchievementsPrefix() != "G") {
            fRaw = ((fRaw & 0xFF) << 24) | ((fRaw & 0xFF00) << 8) | ((fRaw >> 8) & 0xFF00) | ((fRaw >> 24) & 0xFF);
        }
        float fVal = 0.0f;
        std::memcpy(&fVal, &fRaw, sizeof(float));
        QString out = QString::number(fVal, 'g', 6);
        if (!out.contains('.') && !out.contains('e', Qt::CaseInsensitive) && out != "nan" && out != "inf" && out != "-inf") {
            out += ".0";
        }
        return out;
    }

    bool isBE = (m_manager && m_manager->getRetroAchievementsPrefix() == "G") || tag.contains("be");
    uint32_t val = rawDword;
    int width = 8;
    if (tag.startsWith("8-bit") || tag == "8bit" || tag == "byte" || tag.startsWith("bit") || tag == "lower4" || tag == "upper4") {
        uint8_t byteVal = isBE ? static_cast<uint8_t>((rawDword >> 24) & 0xFFU) : static_cast<uint8_t>(rawDword & 0xFFU);
        if (m_manager && !snapshotMemory.empty()) {
            auto [normAddr, _] = m_manager->normalizeAddressForRead(resolvedAddr);
            int64_t idx = m_manager->getIndexForStateDump(normAddr);
            if (idx >= 0 && idx < static_cast<int64_t>(snapshotMemory.size())) {
                byteVal = snapshotMemory[static_cast<size_t>(idx)];
            }
        }
        if (tag == "lower4")
            byteVal &= 0x0FU;
        else if (tag == "upper4")
            byteVal = (byteVal >> 4) & 0x0FU;
        else if (tag.startsWith("bit") && tag.length() == 4 && tag[3].isDigit()) {
            int bit = tag[3].digitValue();
            return ((byteVal >> bit) & 1U) ? "1" : "0";
        }
        val = byteVal;
        width = 2;
    } else if (tag.startsWith("16-bit") || tag == "16bit" || tag == "short") {
        val = isBE ? ((rawDword >> 16) & 0xFFFFU) : (rawDword & 0xFFFFU);
        width = 4;
    } else if (tag.startsWith("24-bit") || tag == "24bit") {
        val = isBE ? ((rawDword >> 8) & 0xFFFFFFU) : (rawDword & 0xFFFFFFU);
        width = 6;
    }

    if (m_hexMode) {
        return "0x" + QString("%1").arg(val, width, 16, QChar('0')).toUpper();
    }
    return QString::number(val);
}

void StructureHierarchyWidget::applySizeToItem(QTreeWidgetItem* item, const QString& newSize) {
    if (!item)
        return;

    QTreeWidgetItem* metaItem = (item->treeWidget() == m_metadataTree) ? item : getTwinItem(item);

    if (metaItem) {
        metaItem->setText(META_COL_SIZE, newSize);
    }
}

void StructureHierarchyWidget::onMetadataItemDoubleClicked(QTreeWidgetItem* item, int column) {
    if (!item)
        return;

    QTreeWidgetItem* hierItem = getTwinItem(item);
    if (!hierItem)
        hierItem = item;

    if (column == META_COL_SIZE) {
        if (isPointerItem(hierItem)) {
            QString emuName = m_manager ? m_manager->getEmulatorName() : "Emulator";
            QString ptrDesc = m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer";
            emit statusMessageRequested(QString("Pointer size is locked to active architecture (%1: %2)").arg(emuName, ptrDesc));
            return;
        }
        if (isArrayItem(hierItem) || isInlineArrayItem(hierItem)) {
            emit statusMessageRequested("Array dimensions are managed via Define Array / Code Note editor.");
            return;
        }

        QRect rect = m_metadataTree->visualItemRect(item);
        QPoint globalPos = m_metadataTree->viewport()->mapToGlobal(QPoint(rect.left(), rect.bottom()));
        openSizeDropdown(hierItem, globalPos);
    } else if (column == META_COL_OFFSET) {
        openOffsetEditPopup(hierItem);
    } else {
        // Double-clicking Resolved RAM or Pointer Val navigates in Memory Viewer
        emit followPointerClicked();
    }
}

void StructureHierarchyWidget::onMetadataCustomContextMenu(const QPoint& pos) {
    QTreeWidgetItem* clickedItem = m_metadataTree->itemAt(pos);
    if (clickedItem) {
        QTreeWidgetItem* hierItem = getTwinItem(clickedItem);
        if (!hierItem)
            hierItem = clickedItem;

        if (!m_structureTree->selectedItems().contains(hierItem)) {
            m_structureTree->setCurrentItem(hierItem);
        }
    }

    onTreeCustomContextMenu(m_structureTree->viewport()->mapFromGlobal(m_metadataTree->viewport()->mapToGlobal(pos)));
}

void StructureHierarchyWidget::onTreeCustomContextMenu(const QPoint& pos) {
    auto* clickedItem = m_structureTree->itemAt(pos);

    QMenu menu(this);

    QAction* undoAct = menu.addAction(getThemeIcon(":/icons/undo.svg"), "Undo", this, &StructureHierarchyWidget::undoRequested);
    undoAct->setShortcut(QKeySequence::Undo);
    undoAct->setEnabled(m_canUndo);
    QAction* redoAct = menu.addAction(getThemeIcon(":/icons/redo.svg"), "Redo", this, &StructureHierarchyWidget::redoRequested);
    redoAct->setShortcut(QKeySequence::Redo);
    redoAct->setEnabled(m_canRedo);

    menu.addSeparator();
    const bool hasItems = (m_structureTree->topLevelItemCount() > 0);
    QAction* expandAllAct = menu.addAction(getThemeIcon(":/icons/expand_all.svg"), "Expand All", this, [this]() {
        m_isSyncingExpand = true;
        m_structureTree->expandAll();
        m_metadataTree->expandAll();
        m_isSyncingExpand = false;
    });
    expandAllAct->setProperty("iconPath", ":/icons/expand_all.svg");
    expandAllAct->setEnabled(hasItems);
    QAction* collapseAllAct = menu.addAction(getThemeIcon(":/icons/collapse_all.svg"), "Collapse All", this, [this]() {
        m_isSyncingExpand = true;
        m_structureTree->collapseAll();
        m_metadataTree->collapseAll();
        m_isSyncingExpand = false;
    });
    collapseAllAct->setProperty("iconPath", ":/icons/collapse_all.svg");
    collapseAllAct->setEnabled(hasItems);

    if (!clickedItem) {
        menu.exec(m_structureTree->viewport()->mapToGlobal(pos));
        return;
    }

    // If clicked item is not part of current multi-selection, select it exclusively
    if (!m_structureTree->selectedItems().contains(clickedItem)) {
        m_structureTree->setCurrentItem(clickedItem);
    }

    menu.addSeparator();

    // Standardized clipboard copy choices matching main results view
    auto* copyRaAct = menu.addAction(getThemeIcon(":/icons/copy_ra.svg"), "Copy as RetroAchievements Format", this,
                                     &StructureHierarchyWidget::copyRaRequested);
    copyRaAct->setProperty("iconPath", ":/icons/copy_ra.svg");
    copyRaAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));

    auto* copyNoteAct =
        menu.addAction(getThemeIcon(":/icons/copy_note.svg"), "Copy Code Note", this, &StructureHierarchyWidget::copyNoteRequested);
    copyNoteAct->setProperty("iconPath", ":/icons/copy_note.svg");

    auto* copyAddrAct =
        menu.addAction(getThemeIcon(":/icons/copy.svg"), "Copy Address", this, &StructureHierarchyWidget::copyAddressRequested);
    copyAddrAct->setProperty("iconPath", ":/icons/copy.svg");
    copyAddrAct->setShortcut(QKeySequence::Copy);

    auto* copyValAct =
        menu.addAction(getThemeIcon(":/icons/copy_ra.svg"), "Copy Value", this, &StructureHierarchyWidget::copyValueRequested);
    copyValAct->setProperty("iconPath", ":/icons/copy_ra.svg");
    copyValAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));

    menu.addSeparator();

    // Context menu option to add or edit value descriptions for non-pointer variables
    bool anyDescEligible = !isPointerItem(clickedItem);
    if (!anyDescEligible) {
        for (auto* itm : selectedItemsInOrder()) {
            if (!isPointerItem(itm)) {
                anyDescEligible = true;
                break;
            }
        }
    }
    if (anyDescEligible) {
        auto* descAct = menu.addAction(getThemeIcon(":/icons/copy_note.svg"), "Value Descriptions...", this,
                                       &StructureHierarchyWidget::manageDescriptionsClicked);
        descAct->setProperty("iconPath", ":/icons/copy_note.svg");
        descAct->setShortcut(QKeySequence(Qt::Key_D));
        menu.addSeparator();
    }

    QTreeWidgetItem* meta = getTwinItem(clickedItem);
    bool hasPointerVal = meta && !meta->text(META_COL_VALUE).trimmed().isEmpty() &&
                         meta->text(META_COL_VALUE) != "N/A" && meta->text(META_COL_VALUE) != "0x00000000";

    if (hasPointerVal) {
        auto* followAct = menu.addAction(getThemeIcon(":/icons/follow_pointer.svg"), "Follow Pointer", this,
                                         &StructureHierarchyWidget::followPointerTargetRequested);
        followAct->setProperty("iconPath", ":/icons/follow_pointer.svg");
        followAct->setShortcut(QKeySequence(Qt::Key_F));
        if (!isTemplateInheritedItem(clickedItem)) {
            menu.addSeparator();
        }
    }

    if (!isTemplateInheritedItem(clickedItem)) {
        auto* renameAct = menu.addAction(getThemeIcon(":/icons/rename.svg"), "Rename", this, [this, clickedItem]() {
            m_structureTree->editItem(clickedItem, 0);
        });
        renameAct->setProperty("iconPath", ":/icons/rename.svg");
        renameAct->setShortcut(QKeySequence(Qt::Key_F2));

        auto* editOffsetAct = menu.addAction(getThemeIcon(":/icons/edit_offset.svg"), "Edit Offset...", this, [this, clickedItem]() {
            openOffsetEditPopup(clickedItem);
        });
        editOffsetAct->setProperty("iconPath", ":/icons/edit_offset.svg");
        editOffsetAct->setShortcut(QKeySequence(Qt::Key_E));

        auto* removeAct = menu.addAction(getThemeIcon(":/icons/delete.svg"), "Remove", this, &StructureHierarchyWidget::removeNodeClicked);
        removeAct->setProperty("iconPath", ":/icons/delete.svg");
        removeAct->setShortcut(QKeySequence::Delete);
    }

    menu.exec(m_structureTree->viewport()->mapToGlobal(pos));
}

void StructureHierarchyWidget::onTreeItemChanged(QTreeWidgetItem* item, int column) {
    if (m_structureTree->signalsBlocked() || !item)
        return;

    if (column == 0) {
        QString prevName = item->data(0, ROLE_LAST_VALID_NAME).toString();
        QString newName = item->text(0).trimmed();
        if (newName.isEmpty() || (!prevName.isEmpty() && newName == prevName)) {
            m_structureTree->blockSignals(true);
            item->setText(0, prevName);
            m_structureTree->blockSignals(false);
            return;
        }
        emit aboutToMutateTree("Rename Node");
        m_structureTree->blockSignals(true);
        item->setText(0, newName);
        item->setData(0, ROLE_LAST_VALID_NAME, newName);
        m_structureTree->blockSignals(false);
        emit treeDataChanged();
    }
}

} // namespace PointerFinder2::UI

#define NOMINMAX
#include "StructureWorkspaceDialog.h"

#include "Common/EndianUtils.h"
#include "Core/CodeNotes/CodeNoteHelper.h"
#include "Core/CodeNotes/ExportService.h"
#include "Emulators/Managers/DolphinManager.h"
#include "Emulators/Managers/RALibretroGBAManager.h"
#include "Models/CodeNoteSettings.h"
#include "Models/GlobalSettings.h"
#include "UI/Common/ThemeManager.h"
#include "UI/Dialogs/AddPointerDialog.h"
#include "UI/Dialogs/AddVariableDialog.h"
#include "UI/Dialogs/CloneStrideDialog.h"
#include "UI/Dialogs/EditValueDescriptionsDialog.h"

#include <windows.h>

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMoveEvent>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollBar>
#include <QSettings>
#include <QShowEvent>
#include <QSplitter>
#include <QSplitterHandle>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindowStateChangeEvent>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PointerFinder2::UI {

using namespace PointerFinder2::DataModels;
using namespace PointerFinder2::Core;

namespace {
bool parseHeaderArrayByteSize(const QString& headerComment, CodeNoteEditorWidget* codeNoteEditor, uint32_t* outSize, bool* outIsPointer,
                              const QString& canonicalNote = QString()) {
    QString header = headerComment.trimmed();
    if (header.isEmpty()) {
        if (!canonicalNote.isEmpty()) {
            header = canonicalNote.split('\n').value(0).trimmed();
        } else if (codeNoteEditor) {
            header = codeNoteEditor->toPlainText().split('\n').value(0).trimmed();
        }
    }

    if (outIsPointer) {
        *outIsPointer = header.contains("Pointer", Qt::CaseInsensitive);
    }

    uint32_t totalBytes = 0;
    uint32_t stride = 0;
    if (CodeNoteHierarchyEngine::parseArrayDimensionsFromText(header, totalBytes, stride)) {
        if (outSize) {
            *outSize = totalBytes;
        }
        return true;
    }
    return false;
}

class LockedCenterSplitter;

// Custom handle intercepting mouse drags to preserve the Memory Viewer's fixed width
class LockedCenterHandle : public QSplitterHandle {
  public:
    LockedCenterHandle(Qt::Orientation orientation, LockedCenterSplitter* parent)
        : QSplitterHandle(orientation, reinterpret_cast<QSplitter*>(parent)) {}

  protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            m_mouseOffset = event->pos().x();
        }
        QSplitterHandle::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override;

  private:
    int m_mouseOffset = 0;
};

// Specialized horizontal splitter that locks the center panel (Memory Viewer) to a fixed width
// while allowing dragging either splitter handle to redistribute space strictly between panels 0 and 2.
class LockedCenterSplitter : public QSplitter {
  public:
    using QSplitter::QSplitter;

    void setFixedCenterWidth(int width) {
        m_fixedCenterWidth = width;
    }

    int fixedCenterWidth() const {
        return m_fixedCenterWidth;
    }

    void applySplitterMove(int pos, int index) {
        QList<int> currentSizes = sizes();
        if (currentSizes.size() != 3 || m_fixedCenterWidth <= 0) {
            return;
        }

        int fixedW = m_fixedCenterWidth;
        int totalW = width() - (2 * handleWidth());
        bool panel2Visible = (currentSizes[2] > 0);

        if (!panel2Visible) {
            setSizes({std::max(0, totalW - fixedW), fixedW, 0});
            return;
        }

        int min0 = widget(0) ? widget(0)->minimumWidth() : 280;
        int min2 = widget(2) ? widget(2)->minimumWidth() : 320;
        if (min0 <= 0) min0 = 280;
        if (min2 <= 0) min2 = 320;

        int max0 = totalW - fixedW - min2;
        if (max0 < min0) {
            max0 = min0;
        }

        int new0 = currentSizes[0];
        if (index == 1) {
            // Dragging handle between Structure Hierarchy and Memory Viewer
            new0 = qBound(min0, pos, max0);
        } else if (index == 2) {
            // Dragging handle between Memory Viewer and Code Notes
            int candidate0 = pos - handleWidth() - fixedW;
            new0 = qBound(min0, candidate0, max0);
        }

        int new2 = std::max(min2, totalW - new0 - fixedW);
        setSizes({new0, fixedW, new2});
    }

  protected:
    QSplitterHandle* createHandle() override {
        return new LockedCenterHandle(orientation(), this);
    }

    void resizeEvent(QResizeEvent* event) override {
        QSplitter::resizeEvent(event);
        QList<int> s = sizes();
        if (s.size() == 3 && m_fixedCenterWidth > 0) {
            int total = width() - (2 * handleWidth());
            if (s[2] > 0) {
                int remaining = total - m_fixedCenterWidth;
                int sum02 = s[0] + s[2];
                if (sum02 > 0) {
                    int min0 = widget(0) ? widget(0)->minimumWidth() : 280;
                    int min2 = widget(2) ? widget(2)->minimumWidth() : 320;
                    int new0 = std::max(min0, (remaining * s[0]) / sum02);
                    int new2 = remaining - new0;
                    if (new2 < min2 && remaining >= min0 + min2) {
                        new2 = min2;
                        new0 = remaining - new2;
                    }
                    setSizes({new0, m_fixedCenterWidth, std::max(0, new2)});
                }
            } else {
                setSizes({std::max(0, total - m_fixedCenterWidth), m_fixedCenterWidth, 0});
            }
        }
    }

  private:
    int m_fixedCenterWidth = 0;
};

void LockedCenterHandle::mouseMoveEvent(QMouseEvent* event) {
    if (!(event->buttons() & Qt::LeftButton)) {
        QSplitterHandle::mouseMoveEvent(event);
        return;
    }
    auto* sp = static_cast<LockedCenterSplitter*>(splitter());
    if (!sp) {
        QSplitterHandle::mouseMoveEvent(event);
        return;
    }

    int idx = 1;
    for (int i = 1; i < sp->count(); ++i) {
        if (sp->handle(i) == this) {
            idx = i;
            break;
        }
    }

    int pos = parentWidget()->mapFromGlobal(event->globalPosition().toPoint()).x() - m_mouseOffset;
    sp->applySplitterMove(pos, idx);
}
} // namespace

StructureWorkspaceDialog::StructureWorkspaceDialog(Emulators::IEmulatorManager* manager, QWidget* parent)
    : QDialog(parent), m_manager(manager) {
    setWindowTitle("Pointer Finder 2.0 - Dissect Structure");
    setWindowFlags(Qt::Window | Qt::WindowTitleHint | Qt::WindowSystemMenuHint | Qt::WindowMinMaxButtonsHint |
                   Qt::WindowCloseButtonHint);
    resize(DEFAULT_WINDOW_WIDTH, DEFAULT_WINDOW_HEIGHT);
    setMinimumSize(DEFAULT_WINDOW_WIDTH, DEFAULT_WINDOW_HEIGHT);

    setupLayout();
    updateViewModeComboForEmulator();
    loadWorkspaceSettings();

    if (m_manager && m_manager->isAttached()) {
        m_hierarchyWidget->setEmulatorManager(m_manager);
        refreshMemorySnapshot();
        loadActiveGameData();
        populateAddressDropdown();
        updateStatusPermanentInfo();
        showStatusMessage("Ready");
    } else {
        m_ramStatusLabel->setText("Emulator not attached.");
        m_refreshRamBtn->setEnabled(false);
        updateStatusPermanentInfo();
        showStatusMessage("Not Attached");
    }
}

StructureWorkspaceDialog::~StructureWorkspaceDialog() { saveWorkspaceSettings(); }

QIcon StructureWorkspaceDialog::getThemeIcon(const QString& resourcePath) const {
    return ThemeManager::getIcon(resourcePath, GlobalSettings::activeTheme);
}

void StructureWorkspaceDialog::showStatusMessage(const QString& message, int /*timeout*/) {
    if (m_statusLabel) {
        if (message.startsWith("Status:", Qt::CaseInsensitive)) {
            m_statusLabel->setText(message);
        } else {
            m_statusLabel->setText(QString("Status: %1").arg(message));
        }
    }
}

void StructureWorkspaceDialog::updateStatusPermanentInfo() {
    if (!m_statusPermanentLabel)
        return;
    if (m_manager && m_manager->isAttached()) {
        QString emuName = m_manager->getEmulatorName();
        QString gameIdStr = m_gameData.isValid ? QString(" | Game ID: %1").arg(m_gameData.gameId) : "";
        m_statusPermanentLabel->setText(QString("Attached: %1%2").arg(emuName, gameIdStr));
    } else {
        m_statusPermanentLabel->setText("Not attached");
    }
}

void StructureWorkspaceDialog::keyPressEvent(QKeyEvent* event) {
    // Allow Backspace / Alt+Left and Alt+Right navigation history shortcuts anywhere in
    // the workspace, unless the user is actively typing inside a text input field.
    QWidget* fw = focusWidget();
    bool isTextInput = fw && (qobject_cast<QLineEdit*>(fw) || qobject_cast<QPlainTextEdit*>(fw) || qobject_cast<QTextEdit*>(fw));

    if (!isTextInput) {
        if (event->matches(QKeySequence::Undo)) {
            event->accept();
            onUndoRequested();
            return;
        }
        if (event->matches(QKeySequence::Redo)) {
            event->accept();
            onRedoRequested();
            return;
        }
        if (event->key() == Qt::Key_Backspace || (event->modifiers() & Qt::AltModifier && event->key() == Qt::Key_Left)) {
            if (m_memoryViewer && m_memoryViewer->canNavigateBack()) {
                event->accept();
                m_memoryViewer->navigateBack();
                return;
            }
        }
        if (event->modifiers() & Qt::AltModifier && event->key() == Qt::Key_Right) {
            if (m_memoryViewer && m_memoryViewer->canNavigateForward()) {
                event->accept();
                m_memoryViewer->navigateForward();
                return;
            }
        }
    }
    QDialog::keyPressEvent(event);
}

void StructureWorkspaceDialog::resizeEvent(QResizeEvent* event) {
    QDialog::resizeEvent(event);
    if (!m_isLoadingSettings && isVisible() && !isMaximized() && !isMinimized()) {
        m_lastNormalGeometry = geometry();
    }
}

void StructureWorkspaceDialog::moveEvent(QMoveEvent* event) {
    QDialog::moveEvent(event);
    if (!m_isLoadingSettings && isVisible() && !isMaximized() && !isMinimized()) {
        m_lastNormalGeometry = geometry();
    }
}

void StructureWorkspaceDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (!m_hasAppliedInitialShow) {
        m_hasAppliedInitialShow = true;
        QTimer::singleShot(0, this, [this]() {
            if (!m_mainSplitter || !m_memoryViewer)
                return;
            int reqW = std::max(m_memoryViewer->getContentWidth32Bit(),
                                m_memoryViewer->getContentWidthForMode(m_memoryViewer->getViewMode()));
            m_middleContainer->setFixedWidth(reqW);
            static_cast<LockedCenterSplitter*>(m_mainSplitter)->setFixedCenterWidth(reqW);

            int total = m_mainSplitter->width() - (2 * m_mainSplitter->handleWidth());
            if (!m_savedCodeNotePanelVisible) {
                m_codeNoteEditor->setMinimumWidth(0);
                m_mainSplitter->setSizes({std::max(280, total - reqW), reqW, 0});
            } else {
                m_codeNoteEditor->setMinimumWidth(320);
                int hW = std::max(280, m_savedPanelHierarchyWidth);
                int cW = std::max(320, m_savedPanelCodeNoteWidth);
                int rem = std::max(0, total - reqW);
                if (hW + cW > rem && rem > 0) {
                    int sum = hW + cW;
                    hW = std::max(280, (rem * hW) / sum);
                    cW = std::max(320, rem - hW);
                    hW = std::max(280, rem - cW);
                } else if (rem > hW + cW) {
                    hW = rem - cW;
                }
                m_mainSplitter->setSizes({hW, reqW, cW});
            }
            if (!isMaximized() && !isMinimized()) {
                m_lastNormalGeometry = geometry();
            }
        });
    }
}

void StructureWorkspaceDialog::closeEvent(QCloseEvent* event) {
    saveWorkspaceSettings();
    if (m_hierarchyWidget) {
        m_hierarchyWidget->saveColumnSettings();
    }
    QDialog::closeEvent(event);
}

void StructureWorkspaceDialog::changeEvent(QEvent* event) {
    if (event->type() == QEvent::WindowStateChange) {
        auto* wsEvent = static_cast<QWindowStateChangeEvent*>(event);
        if (isMinimized()) {
            if (wsEvent->oldState() & Qt::WindowMaximized) {
                m_wasMaximizedBeforeMinimize = true;
            }
        } else if (m_wasMaximizedBeforeMinimize && !isMaximized()) {
            QTimer::singleShot(0, this, [this]() {
                if (!isMinimized() && m_wasMaximizedBeforeMinimize) {
                    m_wasMaximizedBeforeMinimize = false;
                    showMaximized();
                }
            });
        } else {
            m_wasMaximizedBeforeMinimize = false;
            m_isEffectivelyMaximized = isMaximized();
            if (!isMaximized() && isVisible() && !m_isLoadingSettings) {
                m_lastNormalGeometry = geometry();
            }
        }
    }
    QDialog::changeEvent(event);
}

void StructureWorkspaceDialog::setupLayout() {
    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* contentWidget = new QWidget(this);
    auto* contentLayout = new QVBoxLayout(contentWidget);
    contentLayout->setContentsMargins(8, 8, 8, 4);
    contentLayout->setSpacing(6);

    // Top Toolbar
    m_addressBar = new DissectAddressBar(contentWidget);
    contentLayout->addWidget(m_addressBar);

    m_mainSplitter = new LockedCenterSplitter(Qt::Horizontal, contentWidget);

    // --- Left Panel: Structure Editor ---
    m_hierarchyWidget = new StructureHierarchyWidget(m_mainSplitter);
    m_hierarchyWidget->setMinimumWidth(280);
    m_mainSplitter->addWidget(m_hierarchyWidget);

    // --- Right Panel: Memory Viewer ---
    m_middleContainer = new QWidget(m_mainSplitter);
    auto* middleLayout = new QVBoxLayout(m_middleContainer);
    middleLayout->setContentsMargins(0, 0, 0, 0);
    middleLayout->setSpacing(6);

    // Top Header Row for Memory Viewer: Re-dump / Refresh RAM, Snapshot Info, and Memory View Selector
    auto* viewerTopRow = new QHBoxLayout();
    viewerTopRow->setContentsMargins(0, 0, 0, 0);
    viewerTopRow->setSpacing(5);

    m_refreshRamBtn = new QPushButton("Refresh RAM", m_middleContainer);
    m_refreshRamBtn->setIcon(getThemeIcon(":/icons/refresh.svg"));
    m_refreshRamBtn->setToolTip("Re-dump / Refresh RAM from active emulator");
    m_refreshRamBtn->setFixedHeight(26);
    m_refreshRamBtn->setAutoDefault(false);
    m_refreshRamBtn->setDefault(false);
    viewerTopRow->addWidget(m_refreshRamBtn);

    m_ramStatusLabel = new QLabel("No dump loaded.", m_middleContainer);
    m_ramStatusLabel->setObjectName("ramStatusLabel");
    m_ramStatusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_ramStatusLabel->setMinimumWidth(0);
    viewerTopRow->addWidget(m_ramStatusLabel);

    viewerTopRow->addStretch(1);

    // Synchronized combo box container to ensure identical widths and dynamic adaptation
    m_selectorsContainer = new QWidget(m_middleContainer);
    auto* selectorsLayout = new QHBoxLayout(m_selectorsContainer);
    selectorsLayout->setContentsMargins(0, 0, 0, 0);
    selectorsLayout->setSpacing(4);

    // Display Mode Selector (always visible, enabled only when Float mode is active)
    m_floatDisplayLabel = new QLabel("Display:", m_selectorsContainer);
    m_floatDisplayCombo = new QComboBox(m_selectorsContainer);
    m_floatDisplayCombo->addItems(
        {"Raw Float", "Time (Seconds)", "Time (Frames 60Hz)", "Time (Frames 50Hz)", "Time (Centiseconds)", "Time (Milliseconds)"});
    m_floatDisplayCombo->setFixedHeight(26);
    m_floatDisplayCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_floatDisplayCombo->setMinimumContentsLength(6);
    m_floatDisplayCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_floatDisplayCombo->setMinimumWidth(95);
    m_floatDisplayLabel->setEnabled(false);
    m_floatDisplayCombo->setEnabled(false);
    selectorsLayout->addWidget(m_floatDisplayLabel);
    selectorsLayout->addWidget(m_floatDisplayCombo, 1);

    selectorsLayout->addSpacing(4);

    // Memory View Mode Selector (consistently right-aligned at the far right)
    m_viewModeLabel = new QLabel("Memory View:", m_selectorsContainer);
    m_viewModeCombo = new QComboBox(m_selectorsContainer);
    m_viewModeCombo->setFixedHeight(26);
    m_viewModeCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_viewModeCombo->setMinimumContentsLength(6);
    m_viewModeCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_viewModeCombo->setMinimumWidth(95);
    selectorsLayout->addWidget(m_viewModeLabel);
    selectorsLayout->addWidget(m_viewModeCombo, 1);

    viewerTopRow->addWidget(m_selectorsContainer, 2);

    middleLayout->addLayout(viewerTopRow);

    m_memoryViewer = new Widgets::MemoryViewerWidget(m_middleContainer);
    m_memoryViewer->setPointerTargetValidator([this](uint32_t val) {
        return m_manager && m_manager->isValidPointerTarget(val);
    });
    middleLayout->addWidget(m_memoryViewer, 1);

    // Enforce the 32-bit content width floor so the splitter cannot shrink Panel 2 past its grid
    int contentWidth32 = m_memoryViewer->getContentWidth32Bit();
    m_middleContainer->setFixedWidth(contentWidth32);
    static_cast<LockedCenterSplitter*>(m_mainSplitter)->setFixedCenterWidth(contentWidth32);

    // Memory Controls Bar (positioned at bottom)
    auto* viewerBottomRow = new QHBoxLayout();
    viewerBottomRow->setSpacing(6);

    m_navBackBtn = new QPushButton(this);
    m_navBackBtn->setIcon(getThemeIcon(":/icons/undo.svg"));
    m_navBackBtn->setToolTip("Navigate Back (Backspace / Alt+Left)");
    m_navBackBtn->setFixedHeight(26);
    m_navBackBtn->setFixedWidth(28);
    m_navBackBtn->setEnabled(false);
    m_navBackBtn->setAutoDefault(false);
    m_navBackBtn->setDefault(false);
    viewerBottomRow->addWidget(m_navBackBtn);

    m_navForwardBtn = new QPushButton(this);
    m_navForwardBtn->setIcon(getThemeIcon(":/icons/redo.svg"));
    m_navForwardBtn->setToolTip("Navigate Forward (Alt+Right)");
    m_navForwardBtn->setFixedHeight(26);
    m_navForwardBtn->setFixedWidth(28);
    m_navForwardBtn->setEnabled(false);
    m_navForwardBtn->setAutoDefault(false);
    m_navForwardBtn->setDefault(false);
    viewerBottomRow->addWidget(m_navForwardBtn);

    m_navHistoryLabel = new QLabel("0/0", m_middleContainer);
    m_navHistoryLabel->setObjectName("navHistoryLabel");
    viewerBottomRow->addWidget(m_navHistoryLabel);

    viewerBottomRow->addStretch();

    viewerBottomRow->addWidget(new QLabel("Go to (Hex):", m_middleContainer));
    m_goToAddressEdit = new QLineEdit(m_middleContainer);
    m_goToAddressEdit->setMinimumWidth(90);
    m_goToAddressEdit->setMaximumWidth(120);
    m_goToAddressEdit->setFixedHeight(26);
    m_goToAddressBtn = new QPushButton("Go", m_middleContainer);
    m_goToAddressBtn->setIcon(getThemeIcon(":/icons/follow_pointer.svg"));
    m_goToAddressBtn->setFixedHeight(26);
    m_goToAddressBtn->setAutoDefault(false);
    m_goToAddressBtn->setDefault(false);
    viewerBottomRow->addWidget(m_goToAddressEdit);
    viewerBottomRow->addWidget(m_goToAddressBtn);

    middleLayout->addLayout(viewerBottomRow);

    m_mainSplitter->addWidget(m_middleContainer);

    // --- Panel 3: Code Note Hierarchy Fixer ---
    m_codeNoteEditor = new CodeNoteEditorWidget(m_mainSplitter);
    m_codeNoteEditor->setMinimumWidth(320);
    m_mainSplitter->addWidget(m_codeNoteEditor);

    m_mainSplitter->setCollapsible(0, false);
    m_mainSplitter->setCollapsible(1, false);
    m_mainSplitter->setCollapsible(2, true);

    // Keep Panel 2 locked to its 32-bit content width (stretch factor 0) while letting Panels 0 & 2 absorb window resizing
    m_mainSplitter->setStretchFactor(0, 1);
    m_mainSplitter->setStretchFactor(1, 0);
    m_mainSplitter->setStretchFactor(2, 1);
    contentLayout->addWidget(m_mainSplitter, 1);

    rootLayout->addWidget(contentWidget, 1);

    // Dedicated Structure Dissect Status Bar matching main PF2 window
    m_statusBar = new QStatusBar(this);
    m_statusBar->setSizeGripEnabled(false);

    m_statusLabel = new QLabel("Status: Ready", this);
    m_statusPermanentLabel = new QLabel(this);
    m_statusPermanentLabel->setObjectName("statusPermanentLabel");

    m_statusBar->addWidget(m_statusLabel, 1);
    m_statusBar->addPermanentWidget(m_statusPermanentLabel);
    rootLayout->addWidget(m_statusBar);

    // Memory Viewer Connections
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::addressSelected, this, &StructureWorkspaceDialog::onAddressSelectedInViewer);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::addressDoubleClicked, this,
            &StructureWorkspaceDialog::onAddressDoubleClickedInViewer);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::contextMenuRequested, this, &StructureWorkspaceDialog::onMemoryViewerContextMenu);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::defineArrayRequested, this, &StructureWorkspaceDialog::onDefineArrayRequested);

    // Connect navigation history controls
    connect(m_navBackBtn, &QPushButton::clicked, m_memoryViewer, &Widgets::MemoryViewerWidget::navigateBack);
    connect(m_navForwardBtn, &QPushButton::clicked, m_memoryViewer, &Widgets::MemoryViewerWidget::navigateForward);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::navigationHistoryChanged, this,
            [this](bool canBack, bool canForward, int currentIndex, int totalCount) {
                m_navBackBtn->setEnabled(canBack);
                m_navForwardBtn->setEnabled(canForward);
                if (totalCount > 0) {
                    m_navHistoryLabel->setText(QString("%1/%2").arg(currentIndex).arg(totalCount));
                    showStatusMessage(QString("Navigated history: step %1 of %2").arg(currentIndex).arg(totalCount));
                } else {
                    m_navHistoryLabel->setText("0/0");
                }
            });

    // Connect focus-scoped memory viewer shortcut signals
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::addVariableTriggered, this, &StructureWorkspaceDialog::onAddVariableClicked);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::addPointerTriggered, this, &StructureWorkspaceDialog::onAddPointerClicked);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::followPointerTriggered, this,
            &StructureWorkspaceDialog::onFollowPointerInViewerTriggered);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::locateInHierarchyTriggered, this, &StructureWorkspaceDialog::onLocateInHierarchyClicked);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::removeDocumentationTriggered, this, [this](uint32_t address) {
        uint32_t rootArrSize = 0;
        bool rootArr = isRootArray(&rootArrSize);
        m_hierarchyWidget->removeDocumentationAtAddress(address, m_currentBaseAddress, m_snapshotMemory, rootArr);
        QString addrStr = m_manager ? m_manager->formatDisplayAddress(address) : QString::number(address, 16).toUpper();
        showStatusMessage(QString("Removed documentation at address 0x%1").arg(addrStr));
    });

    // Connect clipboard copy signals from Memory Viewer directly to dedicated viewer copy slots
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::copyAddressTriggered, this, &StructureWorkspaceDialog::onCopyViewerAddress);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::copyValueTriggered, this, &StructureWorkspaceDialog::onCopyViewerValue);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::copyRaTriggered, this, &StructureWorkspaceDialog::onCopyViewerAsRaFormat);
    connect(m_memoryViewer, &Widgets::MemoryViewerWidget::copyCodeNoteTriggered, this, &StructureWorkspaceDialog::onCopyViewerAsCodeNote);

    // Hierarchy Widget Connections
    connect(m_hierarchyWidget, &StructureHierarchyWidget::addVariableClicked, this, &StructureWorkspaceDialog::onAddVariableClicked);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::addPointerClicked, this, &StructureWorkspaceDialog::onAddPointerClicked);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::manageDescriptionsClicked, this, &StructureWorkspaceDialog::onManageDescriptionsClicked);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::followPointerClicked, this, &StructureWorkspaceDialog::onFollowPointerClicked);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::followPointerTargetRequested, this,
            &StructureWorkspaceDialog::onFollowTreePointerTargetRequested);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::removeNodeClicked, this, &StructureWorkspaceDialog::onRemoveNodeClicked);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::aboutToMutateTree, this, [this](const QString& label) {
        if (m_currentBaseAddress != 0) {
            m_pendingMutationLabel = label;
            m_pendingUndoSnapshot = {m_currentBaseAddress, m_canonicalNoteText, label};
            m_hasPendingUndoSnapshot = true;
        }
    });
    connect(m_hierarchyWidget, &StructureHierarchyWidget::undoRequested, this, &StructureWorkspaceDialog::onUndoRequested);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::redoRequested, this, &StructureWorkspaceDialog::onRedoRequested);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::treeDataChanged, this, &StructureWorkspaceDialog::onTreeDataChanged);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::treeSelectionChanged, this, &StructureWorkspaceDialog::onTreeSelectionChanged);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::statusMessageRequested, this,
            [this](const QString& message) { showStatusMessage(message); });

    connect(m_hierarchyWidget, &StructureHierarchyWidget::copyRaRequested, this, &StructureWorkspaceDialog::onCopySelectedAsRaFormat);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::copyNoteRequested, this, &StructureWorkspaceDialog::onCopySelectedAsCodeNote);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::copyAddressRequested, this, &StructureWorkspaceDialog::onCopySelectedAddress);
    connect(m_hierarchyWidget, &StructureHierarchyWidget::copyValueRequested, this, &StructureWorkspaceDialog::onCopySelectedValue);

    // Memory Controls
    connect(m_refreshRamBtn, &QPushButton::clicked, this, &StructureWorkspaceDialog::onRefreshRamClicked);
    connect(m_goToAddressBtn, &QPushButton::clicked, this, &StructureWorkspaceDialog::onGoToAddressClicked);
    connect(m_goToAddressEdit, &QLineEdit::returnPressed, this, &StructureWorkspaceDialog::onGoToAddressClicked);
    connect(m_viewModeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &StructureWorkspaceDialog::onViewModeChanged);
    connect(m_floatDisplayCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            &StructureWorkspaceDialog::onFloatDisplayModeChanged);

    // Address Bar Connections
    connect(m_addressBar, &DissectAddressBar::newAddressClicked, this, &StructureWorkspaceDialog::onNewAddressClicked);
    connect(m_addressBar, &DissectAddressBar::cloneStrideClicked, this, &StructureWorkspaceDialog::onCloneStrideClicked);
    connect(m_addressBar, &DissectAddressBar::deleteAddressClicked, this, &StructureWorkspaceDialog::onDeleteAddressClicked);
    connect(m_addressBar, &DissectAddressBar::addressSelected, this, &StructureWorkspaceDialog::onAddressSelectedFromBar);
    connect(m_addressBar, &DissectAddressBar::saveUserTxtClicked, this, &StructureWorkspaceDialog::onSaveUserTxtClicked);
    connect(m_addressBar, &DissectAddressBar::revertServerClicked, this, &StructureWorkspaceDialog::onRevertServerClicked);
    connect(m_addressBar, &DissectAddressBar::resetClicked, this, &StructureWorkspaceDialog::onResetClicked);
    connect(m_addressBar, &DissectAddressBar::toggleCodeNotePanelClicked, this, &StructureWorkspaceDialog::onToggleCodeNotePanelClicked);

    // Code Note Panel Connections
    connect(m_codeNoteEditor, &CodeNoteEditorWidget::fixHierarchyClicked, this, &StructureWorkspaceDialog::onFixHierarchyClicked);
    connect(m_codeNoteEditor, &CodeNoteEditorWidget::hierarchyStyleChanged, this, &StructureWorkspaceDialog::onHierarchyStyleChanged);
    connect(m_codeNoteEditor, &CodeNoteEditorWidget::textEdited, this, &StructureWorkspaceDialog::onCodeNoteTextEdited);
    connect(m_codeNoteEditor, &CodeNoteEditorWidget::statusMessageRequested, this,
            [this](const QString& message) { showStatusMessage(message); });

    connect(m_mainSplitter, &QSplitter::splitterMoved, this, &StructureWorkspaceDialog::onSplitterMoved);
}

void StructureWorkspaceDialog::updateViewModeComboForEmulator() {
    if (!m_viewModeCombo)
        return;

    bool isBE = (m_manager && m_manager->getRetroAchievementsPrefix() == "G");
    QString currentText = m_viewModeCombo->currentText();

    m_viewModeCombo->blockSignals(true);
    m_viewModeCombo->clear();

    if (isBE) {
        m_viewModeCombo->addItems({"8-bit", "16-bit", "32-bit BE", "Float BE"});
    } else {
        m_viewModeCombo->addItems({"8-bit", "16-bit", "32-bit", "Float"});
    }

    int targetIdx = m_viewModeCombo->findText(currentText);
    if (targetIdx != -1) {
        m_viewModeCombo->setCurrentIndex(targetIdx);
    } else {
        if (currentText == "Float" && isBE) {
            targetIdx = m_viewModeCombo->findText("Float BE");
        } else if (currentText == "Float BE" && !isBE) {
            targetIdx = m_viewModeCombo->findText("Float");
        } else if (currentText == "32-bit" && isBE) {
            targetIdx = m_viewModeCombo->findText("32-bit BE");
        } else if (currentText == "32-bit BE" && !isBE) {
            targetIdx = m_viewModeCombo->findText("32-bit");
        }

        if (targetIdx != -1) {
            m_viewModeCombo->setCurrentIndex(targetIdx);
        } else {
            m_viewModeCombo->setCurrentIndex(2); // Default to 32-bit / 32-bit BE
        }
    }

    m_viewModeCombo->blockSignals(false);
    onViewModeChanged();
}

bool StructureWorkspaceDialog::confirmSaveUserTxt() {
    uint32_t activeAddr = m_currentBaseAddress;
    if (activeAddr == 0)
        return false;

    QString addrStr = m_manager ? m_manager->formatDisplayAddress(activeAddr) : QString::number(activeAddr, 16).toUpper();
    QString noteTitle = "Untitled Note";

    auto it = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == activeAddr; });
    if (it != m_gameData.notes.end() && !it->title.isEmpty()) {
        noteTitle = it->title;
    }

    QFileInfo fi(m_gameData.userTxtPath);
    QString fileName = fi.fileName().isEmpty() ? "User.txt" : fi.fileName();

    int modifiedOrLocalCount = 0;
    for (const auto& n : m_gameData.notes) {
        if (n.isModified || n.isLocalOnly)
            modifiedOrLocalCount++;
    }

    QMessageBox msgBox(this);
    msgBox.setWindowTitle("Confirm Save to User.txt");
    if (modifiedOrLocalCount > 1) {
        msgBox.setText(QString("Save all %1 pending local/modified code notes to %2?").arg(modifiedOrLocalCount).arg(fileName));
    } else {
        msgBox.setText(QString("Save changes for address 0x%1 to %2?").arg(addrStr, fileName));
    }

    msgBox.setInformativeText(QString("Structure: %1\nTarget File: %2\n\n"
                                      "This will write your local developer note override to disk. "
                                      "The modified note will take precedence over the server baseline in future sessions.")
                                  .arg(noteTitle, fileName));
    msgBox.setIcon(QMessageBox::Question);

    QPushButton* saveBtn = msgBox.addButton("Save", QMessageBox::AcceptRole);
    msgBox.addButton("Cancel", QMessageBox::RejectRole);
    msgBox.setDefaultButton(saveBtn);
    msgBox.exec();

    return msgBox.clickedButton() == saveBtn;
}

bool StructureWorkspaceDialog::confirmRevertServer() {
    uint32_t activeAddr = m_currentBaseAddress;
    if (activeAddr == 0)
        return false;

    QString addrStr = m_manager ? m_manager->formatDisplayAddress(activeAddr) : QString::number(activeAddr, 16).toUpper();
    QString noteTitle = "Untitled Note";

    auto it = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == activeAddr; });
    if (it != m_gameData.notes.end() && !it->title.isEmpty()) {
        noteTitle = it->title;
    }

    QFileInfo fi(m_gameData.userTxtPath);
    QString fileName = fi.fileName().isEmpty() ? "User.txt" : fi.fileName();

    QMessageBox msgBox(this);
    msgBox.setWindowTitle("Confirm Revert to Server");
    msgBox.setText(QString("Discard local changes and revert address 0x%1 to server note?").arg(addrStr));
    msgBox.setInformativeText(QString("Structure: %1\nTarget File: %2\n\n"
                                      "Warning: All local overrides for this address will be permanently removed from %2. "
                                      "The structure hierarchy and note text will revert to the server baseline.")
                                  .arg(noteTitle, fileName));
    msgBox.setIcon(QMessageBox::Warning);

    QPushButton* revertBtn = msgBox.addButton("Revert", QMessageBox::DestructiveRole);
    QPushButton* cancelBtn = msgBox.addButton("Cancel", QMessageBox::RejectRole);
    msgBox.setDefaultButton(cancelBtn);
    msgBox.exec();

    return msgBox.clickedButton() == revertBtn;
}

bool StructureWorkspaceDialog::confirmReset() {
    QMessageBox msgBox(this);
    msgBox.setWindowTitle("Confirm Workspace Reset");
    msgBox.setText("Reload all game code notes and structures from disk?");
    msgBox.setInformativeText("Warning: Any unsaved modifications in the Structure Hierarchy or Code Note Editor "
                              "that have not been saved to User.txt will be discarded.\n\n"
                              "Both Notes.json and User.txt will be reloaded from disk.");
    msgBox.setIcon(QMessageBox::Warning);

    QPushButton* resetBtn = msgBox.addButton("Reset", QMessageBox::DestructiveRole);
    QPushButton* cancelBtn = msgBox.addButton("Cancel", QMessageBox::RejectRole);
    msgBox.setDefaultButton(cancelBtn);
    msgBox.exec();

    return msgBox.clickedButton() == resetBtn;
}

bool StructureWorkspaceDialog::loadActiveGameData() {
    if (!m_manager || !m_manager->isAttached())
        return false;
    bool loaded = RaStorageService::loadActiveGameData(m_manager->getProcessHandle(), m_gameData);
    if (loaded) {
        updateStatusPermanentInfo();
    }
    return loaded;
}

void StructureWorkspaceDialog::populateAddressDropdown(bool autoNavigate) {
    m_addressBar->populateAddressDropdown(m_gameData, m_currentBaseAddress, autoNavigate);
    updateStatusPermanentInfo();
}

void StructureWorkspaceDialog::onAddressSelectedFromBar(uint32_t address, bool autoNavigate) {
    selectAddressInUI(address, autoNavigate);
    QString addrStr = m_manager ? m_manager->formatDisplayAddress(address) : QString::number(address, 16).toUpper();
    showStatusMessage(QString("Loaded structure for address 0x%1").arg(addrStr));
}

void StructureWorkspaceDialog::onNewAddressClicked() {
    uint32_t defaultAddr = (m_currentViewerSelectedAddress != 0) ? m_currentViewerSelectedAddress : m_currentBaseAddress;
    NewAddressDialog dialog(m_manager, defaultAddr, this);

    if (dialog.exec() == QDialog::Accepted) {
        uint32_t address = dialog.getAddress();
        if (address == 0)
            return;

        QString initialNote = dialog.getInitialCodeNote();

        // Check if address already exists in code notes
        auto it = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == address; });

        if (it != m_gameData.notes.end()) {
            auto reply =
                QMessageBox::question(this, "Address Exists",
                                      QString("A code note for address 0x%1 already exists (%2).\n\nWould you like to switch to it?")
                                          .arg(QString::number(address, 16).toUpper().rightJustified(8, '0'), it->title),
                                      QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (reply == QMessageBox::Yes) {
                selectAddressInUI(address, true);
            }
            return;
        }

        RaCodeNote newNote;
        newNote.address = address;
        newNote.addressHex = "0x" + QString("%1").arg(address, 8, 16, QChar('0')).toUpper();
        newNote.noteText = initialNote;
        newNote.diskNoteText.clear();
        newNote.title = RaStorageService::extractTitleFromNote(initialNote);
        newNote.author = "Local";
        newNote.isModified = false;
        newNote.isLocalOnly = true;
        newNote.hasUnsavedChanges = true;

        m_gameData.notes.push_back(newNote);

        populateAddressDropdown(true);
        selectAddressInUI(address, true);

        QString addrStr = m_manager ? m_manager->formatDisplayAddress(address) : QString::number(address, 16).toUpper();
        showStatusMessage(QString("Created new address structure at 0x%1").arg(addrStr));
    }
}

void StructureWorkspaceDialog::onCloneStrideClicked() {
    uint32_t activeAddr = m_currentBaseAddress;
    if (activeAddr == 0 || !m_gameData.isValid)
        return;

    QString currentNote = m_codeNoteEditor ? m_codeNoteEditor->toPlainText() : "";
    if (currentNote.trimmed().isEmpty()) {
        auto it =
            std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == activeAddr; });
        if (it != m_gameData.notes.end()) {
            currentNote = it->noteText;
        }
    }

    CloneStrideDialog dialog(m_manager, activeAddr, currentNote, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    auto generated = dialog.getGeneratedNotes();
    if (generated.empty())
        return;

    int addedCount = 0;
    int updatedCount = 0;

    for (const auto& g : generated) {
        auto it =
            std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == g.address; });

        if (it != m_gameData.notes.end()) {
            it->noteText = g.noteText;
            it->title = g.title;
            it->isModified = !it->isLocalOnly;
            it->hasUnsavedChanges = (it->noteText != it->diskNoteText);
            updatedCount++;
        } else {
            RaCodeNote newNote;
            newNote.address = g.address;
            newNote.addressHex = "0x" + QString("%1").arg(g.address, 8, 16, QChar('0')).toUpper();
            newNote.noteText = g.noteText;
            newNote.diskNoteText.clear();
            newNote.title = g.title;
            newNote.author = "Local";
            newNote.isModified = false;
            newNote.isLocalOnly = true;
            newNote.hasUnsavedChanges = true;
            m_gameData.notes.push_back(newNote);
            addedCount++;
        }
    }

    populateAddressDropdown(false);
    updateToolbarButtonStates();

    // Switch to the next generated note in sequence so the developer can immediately inspect it in Memory Viewer
    uint32_t nextInspectAddr = (generated.size() > 1) ? generated[1].address : generated[0].address;
    selectAddressInUI(nextInspectAddr, true);

    showStatusMessage(
        QString("Batch cloned %1 sequential note(s) (%2 new, %3 updated). Click 'Reset' to discard or 'Save to User.txt' to commit.")
            .arg(generated.size())
            .arg(addedCount)
            .arg(updatedCount));
}

void StructureWorkspaceDialog::onDeleteAddressClicked() {
    uint32_t activeAddr = m_currentBaseAddress;
    if (activeAddr == 0)
        return;

    QString addrStr = m_manager ? m_manager->formatDisplayAddress(activeAddr) : QString::number(activeAddr, 16).toUpper();

    auto reply = QMessageBox::question(
        this, "Remove Address", QString("Are you sure you want to remove address 0x%1 from the address list and User.txt?").arg(addrStr),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (reply != QMessageBox::Yes)
        return;

    RaStorageService::deleteLocalNote(m_gameData, activeAddr);

    m_currentBaseAddress = 0;
    populateAddressDropdown(true);

    uint32_t nextAddr = m_addressBar->getSelectedAddress();
    if (nextAddr != 0) {
        selectAddressInUI(nextAddr, true);
    } else {
        m_hierarchyWidget->clearTree();
        m_codeNoteEditor->clear();
        updateOffsetPreview();
        updateToolbarButtonStates();
    }

    showStatusMessage(QString("Removed address 0x%1 from address list and User.txt").arg(addrStr));
}

void StructureWorkspaceDialog::selectAddressInUI(uint32_t address, bool navigate) {
    if (m_lastSyncedAddress != 0 && m_lastSyncedAddress != address) {
        flushPendingEditorBuffer();
    }

    auto it = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == address; });

    if (it == m_gameData.notes.end())
        return;

    m_currentBaseAddress = address;
    m_lastSyncedAddress = address;
    m_canonicalNoteText = it->noteText;
    m_canonicalNoteText.replace("\r\n", "\n").replace('\r', '\n');
    m_editorDirty = false;
    m_addressBar->selectAddressInUI(address);

    // Keep m_isSyncing true throughout the entire note and tree population sequence so the original note is preserved untouched
    m_isSyncing = true;
    const bool useUnicode = m_codeNoteEditor && m_codeNoteEditor->isUnicodeTree();
    if (useUnicode) {
        QString hdr;
        auto parsed = CodeNoteHierarchyEngine::parseLinesToTree(m_canonicalNoteText.split(QRegularExpression("[\r\n]+")), hdr);
        auto merged = CodeNoteHierarchyEngine::mergeTree(parsed);
        QString preview = CodeNoteHierarchyEngine::rebuildTextFromTree(
            merged, 0, true, m_codeNoteEditor->isIndentDescriptions(), hdr, {}, 0, DataModels::GlobalSettings::codeNoteSuffix,
            DataModels::GlobalSettings::codeNoteAutoPopulatePointers,
            m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer", DataModels::GlobalSettings::codeNotePrefix);
        m_codeNoteEditor->setPlainText(preview.trimmed());
        m_codeNoteEditor->setReadOnly(true);
    } else {
        m_codeNoteEditor->setPlainText(m_canonicalNoteText);
        m_codeNoteEditor->setReadOnly(false);
    }

    // Populate tree non-destructively without altering or rewriting original user note text
    populateTreeFromCodeNote(m_canonicalNoteText);
    m_isSyncing = false;

    if (navigate) {
        navigateToAddress(address);
    }
    updateEditorStatusIndicators();
    updateHierarchyActionStates();
    updateToolbarButtonStates();
    updateStatusPermanentInfo();
}

void StructureWorkspaceDialog::populateTreeFromCodeNote(const QString& noteText) {
    bool wasSyncing = m_isSyncing;
    m_isSyncing = true;

    QString text = noteText.trimmed();
    if (text.isEmpty()) {
        m_hierarchyWidget->clearTree();
        m_headerComment.clear();
        m_isSyncing = wasSyncing;
        return;
    }

    m_headerComment.clear();
    QStringList lines = text.split(QRegularExpression("[\r\n]+"));
    auto parsedTree = CodeNoteHierarchyEngine::parseLinesToTree(lines, m_headerComment);
    auto mergedTree = CodeNoteHierarchyEngine::mergeTree(parsedTree);

    // Block tree signals to prevent redundant settings.ini and sync updates during population
    m_hierarchyWidget->populateFromNodes(mergedTree, m_headerComment);

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
    updateOffsetPreview();
    updateMemoryHighlights();

    m_isSyncing = wasSyncing;
}

bool StructureWorkspaceDialog::saveActiveNoteToUserTxt() {
    uint32_t activeAddr = m_currentBaseAddress;
    if (activeAddr == 0)
        return false;

    // Capture current memory viewer location and cursor to prevent jumping
    uint32_t savedCursor = (m_currentViewerSelectedAddress != 0) ? m_currentViewerSelectedAddress : m_memoryViewer->getSelectedAddress();
    int savedScroll = m_memoryViewer->verticalScrollBar()->value();

    // 1. Sync active canonical editor text into active address first (never save Unicode Tree preview art)
    flushPendingEditorBuffer();

    // 2. Batch all local overrides and newly created/cloned notes into a single atomic User.txt write
    std::vector<std::pair<uint32_t, QString>> batch;
    for (const auto& note : m_gameData.notes) {
        if (note.isLocalOnly || note.isModified || note.hasUnsavedChanges) {
            batch.emplace_back(note.address, note.noteText);
        }
    }

    if (RaStorageService::saveNotesBatchToUserTxt(m_gameData, batch)) {
        m_editorDirty = false;
        populateAddressDropdown(false);
        updateEditorStatusIndicators();
        updateToolbarButtonStates();

        // Restore exact cursor and scroll state in Memory Viewer
        if (savedCursor != 0) {
            m_memoryViewer->setSelectedAddress(savedCursor, false, false);
            m_memoryViewer->verticalScrollBar()->setValue(savedScroll);
        }
        return true;
    }
    return false;
}

void StructureWorkspaceDialog::onSaveUserTxtClicked() {
    if (!confirmSaveUserTxt()) {
        return;
    }

    if (saveActiveNoteToUserTxt()) {
        m_addressBar->showSaveFeedback();
        QString addrStr =
            m_manager ? m_manager->formatDisplayAddress(m_currentBaseAddress) : QString::number(m_currentBaseAddress, 16).toUpper();
        showStatusMessage(QString("Structure note for 0x%1 saved to User.txt").arg(addrStr));
    } else {
        showStatusMessage("Failed to save structure note to User.txt");
    }
}

void StructureWorkspaceDialog::onRevertServerClicked() {
    uint32_t activeAddr = m_currentBaseAddress;
    if (activeAddr == 0)
        return;

    if (!confirmRevertServer()) {
        return;
    }

    // Capture current memory viewer location and cursor to prevent jumping
    uint32_t savedCursor = (m_currentViewerSelectedAddress != 0) ? m_currentViewerSelectedAddress : m_memoryViewer->getSelectedAddress();
    int savedScroll = m_memoryViewer->verticalScrollBar()->value();

    if (RaStorageService::revertServerNote(m_gameData, activeAddr)) {
        loadActiveGameData();
        populateAddressDropdown(false);
        selectAddressInUI(activeAddr, false);

        // Restore exact cursor and scroll state in Memory Viewer
        if (savedCursor != 0) {
            m_memoryViewer->setSelectedAddress(savedCursor, false, false);
            m_memoryViewer->verticalScrollBar()->setValue(savedScroll);
        }

        QString addrStr = m_manager ? m_manager->formatDisplayAddress(activeAddr) : QString::number(activeAddr, 16).toUpper();
        showStatusMessage(QString("Changes reverted: restored server note for address 0x%1").arg(addrStr));
    } else {
        showStatusMessage("Failed to revert note to server baseline.");
    }
}

void StructureWorkspaceDialog::onResetClicked() {
    if (!confirmReset()) {
        return;
    }

    uint32_t currentAddr = m_currentBaseAddress;

    // Capture current memory viewer location and cursor to prevent jumping
    uint32_t savedCursor = (m_currentViewerSelectedAddress != 0) ? m_currentViewerSelectedAddress : m_memoryViewer->getSelectedAddress();
    int savedScroll = m_memoryViewer->verticalScrollBar()->value();

    m_lastSyncedAddress = 0;
    m_editorDirty = false;
    m_hasPendingUndoSnapshot = false;
    m_undoStack.clear();
    m_redoStack.clear();
    m_hierarchyWidget->setUndoRedoState(false, false);

    loadActiveGameData();
    populateAddressDropdown(false);
    if (currentAddr != 0) {
        selectAddressInUI(currentAddr, false);

        // Restore exact cursor and scroll state in Memory Viewer
        if (savedCursor != 0) {
            m_memoryViewer->setSelectedAddress(savedCursor, false, false);
            m_memoryViewer->verticalScrollBar()->setValue(savedScroll);
        }
    }

    m_addressBar->showResetFeedback();
    showStatusMessage("Reset completed: reloaded all game code notes from disk.");
}

void StructureWorkspaceDialog::updateToolbarButtonStates() { m_addressBar->updateToolbarButtonStates(m_gameData, m_currentBaseAddress); }

void StructureWorkspaceDialog::applyCenterWidthForActiveViewMode() {
    if (m_isLoadingSettings || !m_memoryViewer || !m_middleContainer || !m_mainSplitter)
        return;
    int reqW = std::max(m_memoryViewer->getContentWidth32Bit(), m_memoryViewer->getContentWidthForMode(m_memoryViewer->getViewMode()));
    m_middleContainer->setFixedWidth(reqW);
    static_cast<LockedCenterSplitter*>(m_mainSplitter)->setFixedCenterWidth(reqW);

    QList<int> s = m_mainSplitter->sizes();
    if (s.size() == 3) {
        int total = m_mainSplitter->width() - (2 * m_mainSplitter->handleWidth());
        if (s[2] > 0) {
            // Keep right edge of Memory Viewer anchored; expand/shrink strictly on the left
            int new2 = s[2];
            int new0 = total - reqW - new2;
            if (new0 < 280) {
                new2 = std::max(320, new2 - (280 - new0));
                new0 = std::max(280, total - reqW - new2);
            }
            m_mainSplitter->setSizes({new0, reqW, new2});
        } else {
            m_mainSplitter->setSizes({std::max(280, total - reqW), reqW, 0});
        }
    }
}

void StructureWorkspaceDialog::onViewModeChanged() {
    QString text = m_viewModeCombo ? m_viewModeCombo->currentText() : "32-bit";

    if (text == "8-bit") {
        m_memoryViewer->setViewMode(Widgets::MemoryViewerWidget::ViewMode::Mode8Bit);
    } else if (text == "16-bit") {
        m_memoryViewer->setViewMode(Widgets::MemoryViewerWidget::ViewMode::Mode16Bit);
    } else if (text == "32-bit") {
        m_memoryViewer->setViewMode(Widgets::MemoryViewerWidget::ViewMode::Mode32Bit);
    } else if (text == "32-bit BE") {
        m_memoryViewer->setViewMode(Widgets::MemoryViewerWidget::ViewMode::Mode32BitBE);
    } else if (text == "Float") {
        m_memoryViewer->setViewMode(Widgets::MemoryViewerWidget::ViewMode::ModeFloat);
    } else if (text == "Float BE") {
        m_memoryViewer->setViewMode(Widgets::MemoryViewerWidget::ViewMode::ModeFloatBE);
    }

    bool isFloat = (text == "Float" || text == "Float BE");
    if (m_floatDisplayLabel)
        m_floatDisplayLabel->setEnabled(isFloat);
    if (m_floatDisplayCombo)
        m_floatDisplayCombo->setEnabled(isFloat);

    applyCenterWidthForActiveViewMode();
    showStatusMessage(QString("Memory View switched to %1").arg(text));
}

void StructureWorkspaceDialog::onFloatDisplayModeChanged() {
    if (!m_floatDisplayCombo || !m_memoryViewer)
        return;

    int idx = m_floatDisplayCombo->currentIndex();
    Widgets::MemoryViewerWidget::FloatDisplayMode mode = Widgets::MemoryViewerWidget::FloatDisplayMode::Raw;

    switch (idx) {
    case 0:
        mode = Widgets::MemoryViewerWidget::FloatDisplayMode::Raw;
        break;
    case 1:
        mode = Widgets::MemoryViewerWidget::FloatDisplayMode::TimeSeconds;
        break;
    case 2:
        mode = Widgets::MemoryViewerWidget::FloatDisplayMode::TimeFrames60;
        break;
    case 3:
        mode = Widgets::MemoryViewerWidget::FloatDisplayMode::TimeFrames50;
        break;
    case 4:
        mode = Widgets::MemoryViewerWidget::FloatDisplayMode::TimeCentiseconds;
        break;
    case 5:
        mode = Widgets::MemoryViewerWidget::FloatDisplayMode::TimeMilliseconds;
        break;
    default:
        break;
    }

    m_memoryViewer->setFloatDisplayMode(mode);

    showStatusMessage(QString("Float display format set to %1").arg(m_floatDisplayCombo->currentText()));
}

void StructureWorkspaceDialog::refreshMemorySnapshot() {
    if (!m_manager || !m_manager->isAttached())
        return;

    m_ramStatusLabel->setText("Reading memory dump...");
    QApplication::processEvents();

    uint32_t start = m_manager->getMainMemoryStart();
    uint32_t size = m_manager->getMainMemorySize();
    auto dump = m_manager->readMemory(start, size);

    if (!dump.empty()) {
        bool isBE = (m_manager->getRetroAchievementsPrefix() == "G");
        m_snapshotMemory = dump;

        // Stack multi-region memory banks seamlessly without extra UI controls
        if (m_manager->getEmulatorName().contains("Wii", Qt::CaseInsensitive)) {
            std::vector<Widgets::MemoryViewerWidget::MemoryRegionDescriptor> regions = {
                {Emulators::EmulatorManager::DolphinManager::MEM1_INGAME_BASE, Emulators::EmulatorManager::DolphinManager::MEM1_SIZE},
                {Emulators::EmulatorManager::DolphinManager::MEM2_INGAME_BASE, Emulators::EmulatorManager::DolphinManager::MEM2_SIZE}};
            m_memoryViewer->setMemoryRegions(std::move(dump), regions, isBE, true);
        } else if (m_manager->getEmulatorName().contains("GBA", Qt::CaseInsensitive)) {
            std::vector<Widgets::MemoryViewerWidget::MemoryRegionDescriptor> regions = {
                {Emulators::EmulatorManager::RALibretroGBAManager::GBA_EWRAM_START,
                 Emulators::EmulatorManager::RALibretroGBAManager::GBA_EWRAM_SIZE},
                {Emulators::EmulatorManager::RALibretroGBAManager::GBA_IWRAM_START,
                 Emulators::EmulatorManager::RALibretroGBAManager::GBA_IWRAM_SIZE}};
            m_memoryViewer->setMemoryRegions(std::move(dump), regions, isBE, true);
        } else {
            m_memoryViewer->setMemoryData(std::move(dump), start, isBE, true);
        }

        m_ramStatusLabel->setText(QString("Snapshot active (%1 KB)").arg(size / 1024));

        uint32_t rootArrSize = 0;
        bool rootArr = isRootArray(&rootArrSize);
        m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
        updateMemoryHighlights();

        showStatusMessage(QString("Memory dump refreshed successfully (%1 KB)").arg(size / 1024));
    } else {
        m_ramStatusLabel->setText("Failed to read memory from emulator.");
        showStatusMessage("Failed to read memory dump from emulator.");
    }
}

void StructureWorkspaceDialog::onRefreshRamClicked() { refreshMemorySnapshot(); }

void StructureWorkspaceDialog::navigateToAddress(uint32_t address) {
    if (!m_memoryViewer->hasData() || address == 0)
        return;

    uint32_t nativeAddr = address;
    if (m_manager)
        nativeAddr = m_manager->unnormalizeAddress(QString::number(address, 16));

    if (m_memoryViewer->isValidAddress(nativeAddr)) {
        m_memoryViewer->setSelectedAddress(nativeAddr, true, true);
    }
}

void StructureWorkspaceDialog::onGoToAddressClicked() {
    QString text = m_goToAddressEdit->text().trimmed();
    if (text.startsWith("0x", Qt::CaseInsensitive))
        text = text.mid(2);

    bool ok = false;
    text.toUInt(&ok, 16);
    if (ok && m_manager) {
        uint32_t nativeAddr = m_manager->unnormalizeAddress(text);
        navigateToAddress(nativeAddr);
        showStatusMessage(QString("Jumped to address 0x%1 in Memory Viewer").arg(text.toUpper()));
    } else {
        showStatusMessage("Invalid address entered for navigation.");
    }
}

void StructureWorkspaceDialog::onAddressSelectedInViewer(uint32_t address) {
    m_currentViewerSelectedAddress = address;
    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    m_hierarchyWidget->updateDynamicArraySelection(address, m_currentBaseAddress, m_snapshotMemory, rootArr, m_headerComment);
    updateOffsetPreview();
    updateMemoryHighlights();
    updateHierarchyActionStates();
}

// Double-clicking in Memory Viewer: If DWORD is a pointer, traverse it; otherwise prompt to add/edit variable
void StructureWorkspaceDialog::onAddressDoubleClickedInViewer(uint32_t address) {
    m_currentViewerSelectedAddress = address;
    uint32_t dwordVal = m_memoryViewer->readDwordAt(address);

    bool isPointer = (dwordVal != 0 && m_manager && m_manager->isValidPointerTarget(dwordVal));
    if (!isPointer && dwordVal != 0 && m_manager && m_memoryViewer->isAddressDocumented(address)) {
        isPointer = m_manager->isValidPointerTarget(dwordVal & ~3U);
    }

    if (isPointer) {
        uint32_t nativeTarget = m_manager->unnormalizeAddress(QString::number(dwordVal, 16));
        navigateToAddress(nativeTarget);
        QString targetStr = m_manager ? m_manager->formatDisplayAddress(nativeTarget) : QString::number(nativeTarget, 16).toUpper();
        showStatusMessage(QString("Followed pointer to target address 0x%1").arg(targetStr));
    } else {
        onAddVariableClicked();
    }
}

std::optional<PointerPath> StructureWorkspaceDialog::getPathForViewerAddress(uint32_t address) const {
    if (address == 0 || m_currentBaseAddress == 0 || !m_manager)
        return std::nullopt;

    auto match = const_cast<StructureWorkspaceDialog*>(this)->findBestScopeForAddress(address);
    if (!match.isValid)
        return std::nullopt;

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    if (auto dynPath = m_hierarchyWidget->buildPathForDynamicScope(match.scopeIdentifier, match.offset, address, m_currentBaseAddress,
                                                                   m_snapshotMemory, rootArr)) {
        return dynPath;
    }

    PointerPath path;
    int32_t pendingOffset = 0;

    auto* ptrNode = static_cast<QTreeWidgetItem*>(match.scopeIdentifier);
    if (ptrNode) {
        std::vector<QTreeWidgetItem*> lineage;
        for (QTreeWidgetItem* curr = ptrNode; curr != nullptr; curr = curr->parent()) {
            lineage.push_back(curr);
        }
        std::reverse(lineage.begin(), lineage.end());

        if (rootArr && !lineage.empty()) {
            int32_t elemOffset = lineage[0]->data(1, Qt::UserRole).toInt();
            path.baseAddress = m_currentBaseAddress + static_cast<uint32_t>(elemOffset);
            for (size_t i = 1; i < lineage.size(); ++i) {
                int32_t off = lineage[i]->data(1, Qt::UserRole).toInt();
                if (m_hierarchyWidget->isPointerItem(lineage[i])) {
                    path.offsets.push_back(pendingOffset + off);
                    pendingOffset = 0;
                } else {
                    pendingOffset += off;
                }
            }
        } else {
            path.baseAddress = m_currentBaseAddress;
            for (auto* node : lineage) {
                int32_t off = node->data(1, Qt::UserRole).toInt();
                if (m_hierarchyWidget->isPointerItem(node)) {
                    path.offsets.push_back(pendingOffset + off);
                    pendingOffset = 0;
                } else {
                    pendingOffset += off;
                }
            }
        }
    } else {
        if (rootArr && match.isArrayScope) {
            path.baseAddress = m_currentBaseAddress + static_cast<uint32_t>(match.offset);
        } else {
            path.baseAddress = m_currentBaseAddress;
            path.offsets.push_back(match.offset);
        }
    }

    if (ptrNode) {
        path.offsets.push_back(pendingOffset + match.offset);
    } else if (path.offsets.empty()) {
        path.offsets.push_back(0);
    }

    path.finalAddress = address;
    return path;
}

void StructureWorkspaceDialog::onCopySelectedAsRaFormat() {
    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    // Prioritize hierarchy tree selection if items are selected
    auto selectedTreeItems = m_hierarchyWidget->selectedItemsInOrder();
    if (!selectedTreeItems.isEmpty() && m_manager) {
        QStringList raStrings;
        for (auto* item : selectedTreeItems) {
            QString trigger = m_hierarchyWidget->formatRetroAchievementsTrigger(item, m_currentBaseAddress, rootArr, m_headerComment);
            if (!trigger.isEmpty()) {
                raStrings.append(trigger);
            }
        }
        if (!raStrings.isEmpty()) {
            QApplication::clipboard()->setText(raStrings.join("_"));
            if (raStrings.size() == 1) {
                showStatusMessage("Copied RetroAchievements trigger to clipboard.");
            } else {
                showStatusMessage(QString("Copied %1 RetroAchievements trigger conditions to clipboard.").arg(raStrings.size()));
            }
        }
        return;
    }

    // Fallback for Memory Viewer selection
    if (m_currentViewerSelectedAddress != 0 && m_manager) {
        onCopyViewerAsRaFormat();
    }
}

void StructureWorkspaceDialog::onCopyViewerAsRaFormat() {
    if (m_currentViewerSelectedAddress == 0 || !m_manager)
        return;

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    // 1. Check if the address directly corresponds to a documented node in the Structure Hierarchy
    QTreeWidgetItem* matchedItem = m_hierarchyWidget->findItemForAddress(m_currentViewerSelectedAddress, m_currentBaseAddress, m_snapshotMemory, rootArr);

    if (matchedItem) {
        QString trigger = m_hierarchyWidget->formatRetroAchievementsTrigger(matchedItem, m_currentBaseAddress, rootArr, m_headerComment);
        if (!trigger.isEmpty()) {
            QApplication::clipboard()->setText(trigger);
            showStatusMessage("Copied RetroAchievements trigger to clipboard.");
            return;
        }
    }

    // 2. Fallback: resolve path through active structure/array scopes
    auto pathOpt = getPathForViewerAddress(m_currentViewerSelectedAddress);
    if (pathOpt.has_value()) {
        ExportService::copyAsRetroAchievementsFormat(pathOpt.value(), m_manager);
        showStatusMessage("Copied RetroAchievements trigger to clipboard.");
    } else {
        showStatusMessage("Cannot generate RA trigger: address is outside active structure scopes.");
    }
}

void StructureWorkspaceDialog::onCopySelectedAsCodeNote() {
    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    // Prioritize hierarchy tree selection if items are selected
    auto selectedTreeItems = m_hierarchyWidget->selectedItemsInOrder();
    if (!selectedTreeItems.isEmpty() && m_manager) {
        QStringList noteStrings;
        CodeNoteSettings settings = CodeNoteSettings::getFromGlobalSettings();
        QString ptrTemplate = m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer";

        for (auto* item : selectedTreeItems) {
            auto pathOpt = m_hierarchyWidget->getPathForTreeItem(item, m_currentBaseAddress, m_snapshotMemory, rootArr);
            if (pathOpt.has_value()) {
                QString szTag = m_hierarchyWidget->getNodeSizeTag(item);
                noteStrings.append(CodeNoteHelper::buildCodeNote(pathOpt->offsets, settings, szTag, item->text(0), ptrTemplate));
            }
        }
        if (!noteStrings.isEmpty()) {
            QApplication::clipboard()->setText(noteStrings.join("\n"));
            if (noteStrings.size() == 1) {
                showStatusMessage("Copied code note to clipboard.");
            } else {
                showStatusMessage(QString("Copied %1 code notes to clipboard.").arg(noteStrings.size()));
            }
        }
        return;
    }

    // Fallback for Memory Viewer selection
    if (m_currentViewerSelectedAddress != 0 && m_manager) {
        onCopyViewerAsCodeNote();
    }
}

void StructureWorkspaceDialog::onCopyViewerAsCodeNote() {
    if (m_currentViewerSelectedAddress == 0 || !m_manager)
        return;

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    QTreeWidgetItem* matchedItem = m_hierarchyWidget->findItemForAddress(m_currentViewerSelectedAddress, m_currentBaseAddress, m_snapshotMemory, rootArr);

    if (matchedItem) {
        auto pathOpt = m_hierarchyWidget->getPathForTreeItem(matchedItem, m_currentBaseAddress, m_snapshotMemory, rootArr);
        if (pathOpt.has_value()) {
            CodeNoteSettings settings = CodeNoteSettings::getFromGlobalSettings();
            QString ptrTemplate = m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer";
            QString szTag = m_hierarchyWidget->getNodeSizeTag(matchedItem);
            QString note = CodeNoteHelper::buildCodeNote(pathOpt->offsets, settings, szTag, matchedItem->text(0), ptrTemplate);
            QApplication::clipboard()->setText(note);
            showStatusMessage("Copied code note to clipboard.");
            return;
        }
    }

    auto pathOpt = getPathForViewerAddress(m_currentViewerSelectedAddress);
    if (pathOpt.has_value()) {
        ExportService::copyAsCodeNote(pathOpt.value(), m_manager);
        showStatusMessage("Copied code note to clipboard.");
    } else {
        showStatusMessage("Cannot generate code note: address is outside active structure scopes.");
    }
}

void StructureWorkspaceDialog::onCopySelectedAddress() {
    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    // Prioritize hierarchy tree selection if items are selected
    auto selectedTreeItems = m_hierarchyWidget->selectedItemsInOrder();
    if (!selectedTreeItems.isEmpty() && m_manager) {
        QStringList addrStrings;
        for (auto* item : selectedTreeItems) {
            uint32_t addr = m_hierarchyWidget->resolveNodeAddress(item, m_currentBaseAddress, m_snapshotMemory, rootArr);
            if (addr != 0) {
                addrStrings.append("0x" + m_manager->formatDisplayAddress(addr));
            }
        }
        if (!addrStrings.isEmpty()) {
            QApplication::clipboard()->setText(addrStrings.join("\n"));
            if (addrStrings.size() == 1) {
                showStatusMessage(QString("Copied address %1 to clipboard.").arg(addrStrings.first()));
            } else {
                showStatusMessage(QString("Copied %1 addresses to clipboard.").arg(addrStrings.size()));
            }
        }
        return;
    }

    // Fallback for Memory Viewer selection
    if (m_currentViewerSelectedAddress != 0 && m_manager) {
        onCopyViewerAddress();
    }
}

void StructureWorkspaceDialog::onCopyViewerAddress() {
    if (m_currentViewerSelectedAddress != 0 && m_manager) {
        QString addrStr = m_manager->formatDisplayAddress(m_currentViewerSelectedAddress);
        QApplication::clipboard()->setText("0x" + addrStr);
        showStatusMessage(QString("Copied address 0x%1 to clipboard.").arg(addrStr));
    }
}

void StructureWorkspaceDialog::onCopySelectedValue() {
    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    // Prioritize hierarchy tree selection if items are selected
    auto selectedTreeItems = m_hierarchyWidget->selectedItemsInOrder();
    if (!selectedTreeItems.isEmpty() && m_manager) {
        QStringList valueStrings;
        for (auto* item : selectedTreeItems) {
            uint32_t addr = m_hierarchyWidget->resolveNodeAddress(item, m_currentBaseAddress, m_snapshotMemory, rootArr);
            if (addr != 0) {
                uint32_t dwordVal = m_memoryViewer ? m_memoryViewer->readDwordAt(addr) : 0;
                if (dwordVal == 0) {
                    auto valOpt = StructureAnalyzer::readMemoryDword(addr, m_manager, m_snapshotMemory);
                    if (valOpt.has_value())
                        dwordVal = valOpt.value();
                }
                valueStrings.append("0x" + QString("%1").arg(dwordVal, 8, 16, QChar('0')).toUpper());
            }
        }
        if (!valueStrings.isEmpty()) {
            QApplication::clipboard()->setText(valueStrings.join("\n"));
            if (valueStrings.size() == 1) {
                showStatusMessage(QString("Copied value %1 to clipboard.").arg(valueStrings.first()));
            } else {
                showStatusMessage(QString("Copied %1 values to clipboard.").arg(valueStrings.size()));
            }
        }
        return;
    }

    // Fallback for Memory Viewer selection
    if (m_currentViewerSelectedAddress != 0 && m_manager) {
        onCopyViewerValue();
    }
}

void StructureWorkspaceDialog::onCopyViewerValue() {
    if (m_currentViewerSelectedAddress != 0 && m_manager) {
        uint32_t dwordVal = m_memoryViewer ? m_memoryViewer->readDwordAt(m_currentViewerSelectedAddress) : 0;
        if (dwordVal == 0) {
            auto valOpt = StructureAnalyzer::readMemoryDword(m_currentViewerSelectedAddress, m_manager, m_snapshotMemory);
            if (valOpt.has_value())
                dwordVal = valOpt.value();
        }
        QString valHex = "0x" + QString("%1").arg(dwordVal, 8, 16, QChar('0')).toUpper();
        QApplication::clipboard()->setText(valHex);
        showStatusMessage(QString("Copied value %1 to clipboard.").arg(valHex));
    }
}

void StructureWorkspaceDialog::onMemoryViewerContextMenu(uint32_t address, const QPoint& globalPos) {
    m_currentViewerSelectedAddress = address;
    updateOffsetPreview();

    QMenu menu(this);

    auto* addVarAct =
        menu.addAction(getThemeIcon(":/icons/bookmark_add.svg"), "Add Variable", this, &StructureWorkspaceDialog::onAddVariableClicked);
    addVarAct->setProperty("iconPath", ":/icons/bookmark_add.svg");
    addVarAct->setShortcut(QKeySequence(Qt::Key_V));

    auto* addPtrAct =
        menu.addAction(getThemeIcon(":/icons/attach.svg"), "Add as Pointer", this, &StructureWorkspaceDialog::onAddPointerClicked);
    addPtrAct->setProperty("iconPath", ":/icons/attach.svg");
    addPtrAct->setShortcut(QKeySequence(Qt::Key_P));

    uint32_t dwordVal = m_memoryViewer->readDwordAt(address);
    bool isPointer = (dwordVal != 0 && m_manager && m_manager->isValidPointerTarget(dwordVal));
    if (!isPointer && dwordVal != 0 && m_manager && m_memoryViewer->isAddressDocumented(address)) {
        isPointer = m_manager->isValidPointerTarget(dwordVal & ~3U);
    }

    auto* followPtrAct = menu.addAction(getThemeIcon(":/icons/follow_pointer.svg"), "Follow Pointer", this, [this, dwordVal]() {
        if (m_manager) {
            uint32_t nativeTarget = m_manager->unnormalizeAddress(QString::number(dwordVal, 16));
            navigateToAddress(nativeTarget);
            QString targetStr = m_manager ? m_manager->formatDisplayAddress(nativeTarget) : QString::number(nativeTarget, 16).toUpper();
            showStatusMessage(QString("Followed pointer: navigated to 0x%1 in Memory Viewer").arg(targetStr));
        }
    });
    followPtrAct->setProperty("iconPath", ":/icons/follow_pointer.svg");
    followPtrAct->setShortcut(QKeySequence(Qt::Key_F));
    followPtrAct->setEnabled(isPointer);

    if (m_memoryViewer->hasRangeSelection() && m_memoryViewer->getRangeEnd() >= m_memoryViewer->getRangeStart()) {
        uint32_t span = m_memoryViewer->getRangeSpan();
        uint32_t rStart = m_memoryViewer->getRangeStart();
        uint32_t rEnd = m_memoryViewer->getRangeEnd();
        auto* defineArrayAct = menu.addAction(getThemeIcon(":/icons/define_array.svg"), QString("Define Array (%1 bytes)...").arg(span),
                                              this, [this, rStart, rEnd, span]() { onDefineArrayRequested(rStart, rEnd, span); });
        defineArrayAct->setProperty("iconPath", ":/icons/define_array.svg");
    }

    if (m_memoryViewer->isAddressDocumented(address)) {
        auto* locateAct = menu.addAction(getThemeIcon(":/icons/find.svg"), "Locate in Structure Hierarchy", this,
                                         &StructureWorkspaceDialog::onLocateInHierarchyClicked);
        locateAct->setProperty("iconPath", ":/icons/find.svg");
        locateAct->setShortcut(QKeySequence(Qt::Key_H));

        uint32_t base = m_manager ? m_manager->unnormalizeAddress(QString::number(m_currentBaseAddress, 16)) : 0;
        if (address != base && !m_memoryViewer->isAddressProjected(address)) {
            menu.addSeparator();
            auto* removeDocAct = menu.addAction(getThemeIcon(":/icons/delete.svg"), "Remove Documentation", this, [this, address]() {
                uint32_t rootArrSize = 0;
                bool rootArr = isRootArray(&rootArrSize);
                pushUndoSnapshot("Remove Documentation", m_currentBaseAddress, m_canonicalNoteText);
                m_hierarchyWidget->removeDocumentationAtAddress(address, m_currentBaseAddress, m_snapshotMemory, rootArr);
                QString addrStr = m_manager ? m_manager->formatDisplayAddress(address) : QString::number(address, 16).toUpper();
                showStatusMessage(QString("Removed documentation at address 0x%1").arg(addrStr));
            });
            removeDocAct->setProperty("iconPath", ":/icons/delete.svg");
            removeDocAct->setShortcut(QKeySequence::Delete);
        }
    }

    menu.addSeparator();

    uint32_t rootArrSizeForCopy = 0;
    bool rootArrForCopy = isRootArray(&rootArrSizeForCopy);
    bool hasDirectNodeMatch =
        (m_hierarchyWidget->findItemForAddress(address, m_currentBaseAddress, m_snapshotMemory, rootArrForCopy) != nullptr);
    bool canCopyScoped = hasDirectNodeMatch || getPathForViewerAddress(address).has_value();

    // Standardized clipboard copy choices consistent with main results view targeting the active memory viewer address
    auto* copyRaAct = menu.addAction(getThemeIcon(":/icons/copy_ra.svg"), "Copy as RetroAchievements Format", this,
                                     &StructureWorkspaceDialog::onCopyViewerAsRaFormat);
    copyRaAct->setProperty("iconPath", ":/icons/copy_ra.svg");
    copyRaAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_C));
    copyRaAct->setEnabled(canCopyScoped);

    auto* copyNoteAct =
        menu.addAction(getThemeIcon(":/icons/copy_note.svg"), "Copy Code Note", this, &StructureWorkspaceDialog::onCopyViewerAsCodeNote);
    copyNoteAct->setProperty("iconPath", ":/icons/copy_note.svg");
    copyNoteAct->setEnabled(canCopyScoped);

    auto* copyAddrAct =
        menu.addAction(getThemeIcon(":/icons/copy.svg"), "Copy Address", this, &StructureWorkspaceDialog::onCopyViewerAddress);
    copyAddrAct->setProperty("iconPath", ":/icons/copy.svg");
    copyAddrAct->setShortcut(QKeySequence::Copy);

    auto* copyValAct =
        menu.addAction(getThemeIcon(":/icons/copy_ra.svg"), "Copy Value", this, &StructureWorkspaceDialog::onCopyViewerValue);
    copyValAct->setProperty("iconPath", ":/icons/copy_ra.svg");
    copyValAct->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_C));

    menu.addSeparator();

    QString displayAddrStr = m_manager ? m_manager->formatDisplayAddress(address) : QString("%1").arg(address, 8, 16, QChar('0')).toUpper();

    auto* newAddrAct = menu.addAction(
        getThemeIcon(":/icons/bookmark_add.svg"), QString("Create New Structure at 0x%1...").arg(displayAddrStr), this, [this, address]() {
            NewAddressDialog dialog(m_manager, address, this);
            if (dialog.exec() == QDialog::Accepted) {
                uint32_t newAddr = dialog.getAddress();
                if (newAddr == 0)
                    return;
                QString initialNote = dialog.getInitialCodeNote();

                RaCodeNote newNote;
                newNote.address = newAddr;
                newNote.addressHex = "0x" + QString("%1").arg(newAddr, 8, 16, QChar('0')).toUpper();
                newNote.noteText = initialNote;
                newNote.title = RaStorageService::extractTitleFromNote(initialNote);
                newNote.author = "Local";
                newNote.isModified = false;
                newNote.isLocalOnly = true;

                m_gameData.notes.push_back(newNote);
                populateAddressDropdown();
                selectAddressInUI(newAddr);

                QString newAddrStr = m_manager ? m_manager->formatDisplayAddress(newAddr) : QString::number(newAddr, 16).toUpper();
                showStatusMessage(QString("Created new address structure at 0x%1").arg(newAddrStr));
            }
        });
    newAddrAct->setProperty("iconPath", ":/icons/bookmark_add.svg");

    menu.exec(globalPos);
}

void StructureWorkspaceDialog::onDefineArrayRequested(uint32_t startAddress, uint32_t endAddress, uint32_t byteCount) {
    Q_UNUSED(endAddress);
    if (byteCount == 0)
        return;

    auto mode = m_memoryViewer->getViewMode();
    int defaultElemSize = (mode == Widgets::MemoryViewerWidget::ViewMode::Mode8Bit)
                              ? 1
                              : ((mode == Widgets::MemoryViewerWidget::ViewMode::Mode16Bit) ? 2 : 4);
    int defaultStride = (byteCount >= static_cast<uint32_t>(defaultElemSize)) ? defaultElemSize : 0;

    // Locate the pointer node whose dereferenced target address matches the start of the array range
    QTreeWidgetItem* targetNode = nullptr;

    std::function<void(QTreeWidgetItem*)> findTargetNode = [&](QTreeWidgetItem* item) {
        if (targetNode)
            return;
        uint32_t derefBase = item->data(0, Qt::UserRole + 4).toUInt();
        if (derefBase == startAddress) {
            targetNode = item;
            return;
        }
        for (int i = 0; i < item->childCount(); ++i) {
            findTargetNode(item->child(i));
        }
    };

    if (m_hierarchyWidget->currentItem()) {
        uint32_t curDeref = m_hierarchyWidget->currentItem()->data(0, Qt::UserRole + 4).toUInt();
        if (curDeref == startAddress) {
            targetNode = m_hierarchyWidget->currentItem();
        }
    }

    if (!targetNode) {
        for (int i = 0; i < m_hierarchyWidget->treeWidget()->topLevelItemCount(); ++i) {
            findTargetNode(m_hierarchyWidget->treeWidget()->topLevelItem(i));
        }
    }

    if (targetNode) {
        if (m_hierarchyWidget->isTemplateInheritedItem(targetNode)) {
            if (auto* srcTmpl = m_hierarchyWidget->getTemplateSourceItem(targetNode)) {
                targetNode = srcTmpl;
            }
        } else if (auto* consumedTmpl = m_hierarchyWidget->getConsumedTemplateItem(targetNode)) {
            targetNode = consumedTmpl;
        }

        int32_t curOff = targetNode->data(2, Qt::UserRole).isValid() ? targetNode->data(2, Qt::UserRole).toInt()
                                                                     : targetNode->data(1, Qt::UserRole).toInt();
        QString curName = targetNode->text(0).trimmed();
        if (curName.startsWith("Pointer to ", Qt::CaseInsensitive))
            curName = curName.mid(11).trimmed();
        if (curName.isEmpty() || curName.compare("Pointer", Qt::CaseInsensitive) == 0)
            curName = "Array";

        DefineArrayDialog dialog(DefineArrayDialog::Mode::UpgradePointer, curName, curOff, startAddress, byteCount, defaultStride,
                                 curName, this);
        if (dialog.exec() != QDialog::Accepted)
            return;

        pushUndoSnapshot("Upgrade Pointer to Array", m_currentBaseAddress, m_canonicalNoteText);

        // Standardized array formatting: ++0x78=[NxM bytes] Pointer to Name
        QString arrayFormatText = dialog.getFullDescription();
        uint32_t finalTotalBytes = dialog.getTotalBytes();

        m_hierarchyWidget->updateNodeDescription(targetNode, arrayFormatText);
        targetNode->setData(0, Qt::UserRole + 5, finalTotalBytes); // Array size in bytes
        targetNode->setData(0, Qt::UserRole + 6, true);            // Array scope flag
        m_memoryViewer->clearRangeSelection();

        uint32_t rootArrSize = 0;
        bool rootArr = isRootArray(&rootArrSize);
        m_hierarchyWidget->applyArrayTemplates(m_headerComment);
        m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
        syncTreeToCodeNoteText();
        updateMemoryHighlights();

        showStatusMessage(QString("Upgraded pointer to %1").arg(arrayFormatText));
    } else {
        auto match = findBestScopeForAddress(startAddress);
        if (match.isValid) {
            auto* scopeNode = static_cast<QTreeWidgetItem*>(match.scopeIdentifier);
            QString scopeLabel = scopeNode ? scopeNode->text(0) : "Root";

            DefineArrayDialog dialog(DefineArrayDialog::Mode::InsertInScope, scopeLabel, match.offset, startAddress, byteCount,
                                     defaultStride, "Array", this);
            if (dialog.exec() != QDialog::Accepted)
                return;

            pushUndoSnapshot("Define Array", m_currentBaseAddress, m_canonicalNoteText);

            QString arrayFormatText = dialog.getFullDescription();
            int32_t chosenOff = dialog.getOffset();
            uint32_t finalTotalBytes = dialog.getTotalBytes();
            bool isPtrArr = dialog.isPointerToArray();

            QTreeWidgetItem* targetParent = scopeNode;
            if (targetParent) {
                if (m_hierarchyWidget->isTemplateInheritedItem(targetParent)) {
                    if (auto* srcTmpl = m_hierarchyWidget->getTemplateSourceItem(targetParent))
                        targetParent = srcTmpl;
                } else if (auto* consumedTmpl = m_hierarchyWidget->getConsumedTemplateItem(targetParent)) {
                    targetParent = consumedTmpl;
                }
            }

            // Preserve an existing non-inline-array node at the chosen offset as element +0x00 inside a new inline array
            QTreeWidgetItem* existingAtOff = nullptr;
            int childCount = targetParent ? targetParent->childCount() : m_hierarchyWidget->treeWidget()->topLevelItemCount();
            for (int i = 0; i < childCount; ++i) {
                QTreeWidgetItem* ch = targetParent ? targetParent->child(i) : m_hierarchyWidget->treeWidget()->topLevelItem(i);
                if (m_hierarchyWidget->isTemplateInheritedItem(ch))
                    continue;
                int32_t chOff = ch->data(2, Qt::UserRole).isValid() ? ch->data(2, Qt::UserRole).toInt()
                                                                    : ch->data(1, Qt::UserRole).toInt();
                if (chOff == chosenOff) {
                    existingAtOff = ch;
                    break;
                }
            }

            if (existingAtOff && !isPtrArr && !m_hierarchyWidget->isInlineArrayItem(existingAtOff)) {
                QTreeWidgetItem* existingMeta = m_hierarchyWidget->getTwinItem(existingAtOff);
                QString existingSize = existingMeta ? existingMeta->text(StructureHierarchyWidget::META_COL_SIZE) : "";
                QString existingFull = existingSize.isEmpty() ? existingAtOff->text(0)
                                                              : QString("[%1] %2").arg(existingSize, existingAtOff->text(0));
                QStringList existingNotes = existingAtOff->data(0, Qt::UserRole + 2).toStringList();

                delete existingAtOff;
                if (existingMeta)
                    delete existingMeta;

                m_hierarchyWidget->insertNodeInScope(targetParent, chosenOff, arrayFormatText, match.isArrayScope);
                if (QTreeWidgetItem* newArrItem = m_hierarchyWidget->currentItem()) {
                    newArrItem->setData(0, Qt::UserRole + 5, finalTotalBytes);
                    newArrItem->setData(0, Qt::UserRole + 6, true);
                    m_hierarchyWidget->insertNodeInScope(newArrItem, 0, existingFull, false);
                    if (QTreeWidgetItem* nestedItem = m_hierarchyWidget->currentItem(); nestedItem && !existingNotes.isEmpty()) {
                        nestedItem->setData(0, Qt::UserRole + 2, existingNotes);
                        nestedItem->setToolTip(0, existingNotes.join("\n"));
                    }
                }
            } else {
                m_hierarchyWidget->insertNodeInScope(targetParent, chosenOff, arrayFormatText, match.isArrayScope);
                if (QTreeWidgetItem* newArrItem = m_hierarchyWidget->currentItem()) {
                    newArrItem->setData(0, Qt::UserRole + 5, finalTotalBytes);
                    newArrItem->setData(0, Qt::UserRole + 6, true);
                }
            }

            m_memoryViewer->clearRangeSelection();

            uint32_t rootArrSize = 0;
            bool rootArr = isRootArray(&rootArrSize);
            m_hierarchyWidget->applyArrayTemplates(m_headerComment);
            m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
            syncTreeToCodeNoteText();
            updateMemoryHighlights();

            showStatusMessage(QString("Defined array: %1").arg(arrayFormatText));
        } else {
            // If range is outside known scopes, offer to create a new Root Array Structure at this address
            QString displayAddrStr =
                m_manager ? m_manager->formatDisplayAddress(startAddress) : QString::number(startAddress, 16).toUpper();
            uint32_t normalizedAddr = m_manager ? m_manager->unnormalizeAddress(displayAddrStr) : startAddress;

            DefineArrayDialog dialog(DefineArrayDialog::Mode::CreateRoot, "", 0, normalizedAddr, byteCount, defaultStride, "Array", this);
            if (dialog.exec() != QDialog::Accepted)
                return;

            uint32_t chosenAddr = dialog.getRootAddress();
            QString initialNote = dialog.getFullDescription();

            RaCodeNote newNote;
            newNote.address = chosenAddr;
            newNote.addressHex = "0x" + QString("%1").arg(chosenAddr, 8, 16, QChar('0')).toUpper();
            newNote.noteText = initialNote;
            newNote.diskNoteText.clear();
            newNote.title = RaStorageService::extractTitleFromNote(initialNote);
            newNote.author = "Local";
            newNote.isModified = false;
            newNote.isLocalOnly = true;
            newNote.hasUnsavedChanges = true;

            m_gameData.notes.push_back(newNote);
            populateAddressDropdown();
            selectAddressInUI(chosenAddr);
            m_memoryViewer->clearRangeSelection();

            showStatusMessage(QString("Created Root Array Structure at 0x%1: %2").arg(displayAddrStr, initialNote));
        }
    }
}

void StructureWorkspaceDialog::onFollowPointerInViewerTriggered() {
    if (m_currentViewerSelectedAddress == 0 || !m_manager)
        return;

    uint32_t dwordVal = m_memoryViewer->readDwordAt(m_currentViewerSelectedAddress);
    bool isPointer = (dwordVal != 0 && m_manager->isValidPointerTarget(dwordVal));
    if (!isPointer && dwordVal != 0 && m_memoryViewer->isAddressDocumented(m_currentViewerSelectedAddress)) {
        isPointer = m_manager->isValidPointerTarget(dwordVal & ~3U);
    }

    if (isPointer) {
        uint32_t nativeTarget = m_manager->unnormalizeAddress(QString::number(dwordVal, 16));
        navigateToAddress(nativeTarget);
        QString targetStr = m_manager ? m_manager->formatDisplayAddress(nativeTarget) : QString::number(nativeTarget, 16).toUpper();
        showStatusMessage(QString("Followed pointer: navigated to 0x%1 in Memory Viewer").arg(targetStr));
        return;
    }

    showStatusMessage("Selected address does not hold a valid pointer target.");
}

void StructureWorkspaceDialog::onFollowTreePointerTargetRequested() {
    auto* current = m_hierarchyWidget->currentItem();
    if (!current || !m_manager)
        return;

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    uint32_t resolved = m_hierarchyWidget->resolveNodeAddress(current, m_currentBaseAddress, m_snapshotMemory, rootArr);
    if (resolved != 0) {
        auto valOpt = StructureAnalyzer::readMemoryDword(resolved, m_manager, m_snapshotMemory);
        if (valOpt.has_value() && valOpt.value() != 0 &&
            (m_manager->isValidPointerTarget(valOpt.value()) || m_manager->isValidPointerTarget(valOpt.value() & ~3U))) {
            uint32_t nativeTarget = m_manager->unnormalizeAddress(QString::number(valOpt.value(), 16));
            navigateToAddress(nativeTarget);
            QString targetStr = m_manager->formatDisplayAddress(nativeTarget);
            showStatusMessage(QString("Followed pointer: navigated to 0x%1 in Memory Viewer").arg(targetStr));
            return;
        }
        navigateToAddress(resolved);
        QString targetStr = m_manager->formatDisplayAddress(resolved);
        showStatusMessage(QString("Navigated to 0x%1 in Memory Viewer").arg(targetStr));
        return;
    }
    showStatusMessage("No pointer target could be resolved.");
}

// Traverses the pointer directly to its pointed destination, establishing the new structure scope
void StructureWorkspaceDialog::onFollowPointerClicked() {
    if (m_memoryViewer && m_memoryViewer->hasFocus()) {
        onFollowPointerInViewerTriggered();
        return;
    }

    // Priority 1: If an item in the Structure Hierarchy is active, navigate to its memory location in RAM
    // (or follow its pointer target if already positioned at that item's RAM address)
    auto* current = m_hierarchyWidget->currentItem();
    if (current) {
        uint32_t rootArrSize = 0;
        bool rootArr = isRootArray(&rootArrSize);
        uint32_t resolved = m_hierarchyWidget->resolveNodeAddress(current, m_currentBaseAddress, m_snapshotMemory, rootArr);
        if (resolved != 0) {
            bool isFollowablePtr = m_hierarchyWidget->isPointerItem(current);
            bool isInlineArr = m_hierarchyWidget->isInlineArrayItem(current);
            if (m_memoryViewer && m_memoryViewer->getSelectedAddress() == resolved && (isFollowablePtr || isInlineArr)) {
                auto valOpt = StructureAnalyzer::readMemoryDword(resolved, m_manager, m_snapshotMemory);
                if (valOpt.has_value() && valOpt.value() != 0 && m_manager &&
                    (m_manager->isValidPointerTarget(valOpt.value()) ||
                     (isFollowablePtr && m_manager->isValidPointerTarget(valOpt.value() & ~3U)))) {
                    uint32_t nativeTarget = m_manager->unnormalizeAddress(QString::number(valOpt.value(), 16));
                    navigateToAddress(nativeTarget);
                    QString targetStr = m_manager->formatDisplayAddress(nativeTarget);
                    showStatusMessage(QString("Followed pointer: navigated to 0x%1 in Memory Viewer").arg(targetStr));
                    return;
                }
            }
            navigateToAddress(resolved);
            QString targetStr = m_manager ? m_manager->formatDisplayAddress(resolved) : QString::number(resolved, 16).toUpper();
            showStatusMessage(QString("Navigated to 0x%1 in Memory Viewer").arg(targetStr));
            return;
        }
    }

    // Priority 2: If an address is selected in Memory Viewer and holds a valid pointer, follow it directly
    if (m_currentViewerSelectedAddress != 0 && m_manager) {
        onFollowPointerInViewerTriggered();
        return;
    }

    showStatusMessage("No pointer target could be resolved.");
}

void StructureWorkspaceDialog::onTreeSelectionChanged() {
    auto* current = m_hierarchyWidget->currentItem();
    if (current) {
        uint32_t rootArrSize = 0;
        bool rootArr = isRootArray(&rootArrSize);
        uint32_t resolved = m_hierarchyWidget->resolveNodeAddress(current, m_currentBaseAddress, m_snapshotMemory, rootArr);
        if (resolved != 0 && m_manager) {
            m_currentViewerSelectedAddress = m_manager->unnormalizeAddress(QString::number(resolved, 16));
            m_hierarchyWidget->clearDynamicArraySelection();
        }
    }
    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
    updateOffsetPreview();
    updateMemoryHighlights();
    updateHierarchyActionStates();
    // Selection change only updates highlights and preview without moving the viewport
}

void StructureWorkspaceDialog::updateMemoryHighlights() {
    if (!m_manager)
        return;

    std::unordered_map<uint32_t, Widgets::MemoryViewerWidget::HighlightInfo> highlights;
    std::vector<Widgets::MemoryViewerWidget::DefinedArrayInfo> definedArrays;
    std::vector<uint32_t> vtableSlotAddrs;

    // Add root array highlight to Memory Viewer if the dissected note declares an array
    uint32_t rootArrSize = 0;
    uint32_t rootArrStride = 0;
    bool rootArr = isRootArray(&rootArrSize);
    CodeNoteHierarchyEngine::parseArrayDimensionsFromText(m_headerComment, rootArrSize, rootArrStride);
    if (rootArr && rootArrSize > 0 && m_currentBaseAddress != 0) {
        uint32_t base = m_manager->unnormalizeAddress(QString::number(m_currentBaseAddress, 16));
        if (base != 0) {
            Widgets::MemoryViewerWidget::DefinedArrayInfo arrInfo;
            arrInfo.name = m_headerComment.isEmpty() ? QString("[%1 bytes] Array").arg(rootArrSize) : m_headerComment.trimmed();
            arrInfo.startAddress = base;
            arrInfo.size = rootArrSize;
            arrInfo.stride = rootArrStride;
            arrInfo.endAddress = base + rootArrSize - 1;
            definedArrays.push_back(arrInfo);
        }
    }

    // Determine whether the root structure note itself declares a pointer
    QString headerText = m_headerComment.trimmed();
    auto noteIt = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(),
                               [&](const RaCodeNote& n) { return n.address == m_currentBaseAddress; });
    if (headerText.isEmpty() && noteIt != m_gameData.notes.end()) {
        headerText = noteIt->title.trimmed();
    }
    bool rootIsPointer = !rootArr && headerText.contains("Pointer", Qt::CaseInsensitive);

    // If the root address represents a pointer, highlight the base pointer in memory (red with mask)
    if (rootIsPointer && m_currentBaseAddress != 0) {
        uint32_t base = m_manager->unnormalizeAddress(QString::number(m_currentBaseAddress, 16));
        if (base != 0) {
            Widgets::MemoryViewerWidget::HighlightInfo info;
            QString rawTitle = (noteIt != m_gameData.notes.end()) ? noteIt->title : headerText;

            static const QRegularExpression sizeTagRegex(R"(^\s*\[([^\]]+)\]\s*)");
            QString cleanName = rawTitle;
            cleanName.remove(sizeTagRegex);
            cleanName = cleanName.trimmed();
            if (cleanName.isEmpty())
                cleanName = rawTitle;

            info.name = cleanName;
            info.offset = "Base";
            info.label = cleanName + " (Base)";
            info.startAddress = base;
            info.size = 4;
            info.isPointer = true;
            info.isChildOfActive = false;

            // Extract pointer mask from header declaration if present, otherwise 0xFFFFFFFF
            static const QRegularExpression maskRx(R"(\&\s*(?:0x([0-9a-fA-F]+)|(\d+)))");
            auto maskMatch = maskRx.match(headerText);
            uint32_t rootMask = 0;
            if (maskMatch.hasMatch()) {
                if (!maskMatch.captured(1).isEmpty()) {
                    rootMask = maskMatch.captured(1).toUInt(nullptr, 16);
                } else if (!maskMatch.captured(2).isEmpty()) {
                    rootMask = maskMatch.captured(2).toUInt(nullptr, 10);
                }
            }
            info.pointerMask = (rootMask != 0) ? rootMask : 0xFFFFFFFF;

            for (uint32_t b = 0; b < 4; ++b) {
                highlights[base + b] = info;
            }

            uint32_t rootPtrArrSize = 0;
            bool rootPtrIsPtr = false;
            if (parseHeaderArrayByteSize(m_headerComment, m_codeNoteEditor, &rootPtrArrSize, &rootPtrIsPtr, m_canonicalNoteText) &&
                rootPtrIsPtr && rootPtrArrSize > 0) {
                auto targetOpt = StructureAnalyzer::readMemoryDword(base, m_manager, m_snapshotMemory);
                if (targetOpt.has_value() && m_manager->isValidPointerTarget(targetOpt.value())) {
                    uint32_t targetBase = m_manager->unnormalizeAddress(QString::number(targetOpt.value(), 16));
                    if (targetBase != 0) {
                        Widgets::MemoryViewerWidget::DefinedArrayInfo arrInfo;
                        arrInfo.name = headerText;
                        arrInfo.startAddress = targetBase;
                        arrInfo.size = rootPtrArrSize;
                        arrInfo.stride = rootArrStride;
                        arrInfo.endAddress = targetBase + rootPtrArrSize - 1;
                        definedArrays.push_back(arrInfo);
                    }
                }
            } else if (m_hierarchyWidget->treeWidget()->topLevelItemCount() > 0) {
                auto targetOpt = StructureAnalyzer::readMemoryDword(base, m_manager, m_snapshotMemory);
                if (targetOpt.has_value() && m_manager->isValidPointerTarget(targetOpt.value())) {
                    uint32_t targetBase = m_manager->unnormalizeAddress(QString::number(targetOpt.value(), 16));
                    if (targetBase != 0) {
                        vtableSlotAddrs.push_back(targetBase);
                    }
                }
            }
        }
    } else if (m_hierarchyWidget->treeWidget()->topLevelItemCount() == 0 && m_currentBaseAddress != 0 && !rootArr) {
        // If this note has no sub-offsets and is a plain variable, document the root base address itself as a single variable
        auto it = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(),
                               [&](const RaCodeNote& n) { return n.address == m_currentBaseAddress; });
        if (it != m_gameData.notes.end()) {
            uint32_t base = m_manager->unnormalizeAddress(QString::number(m_currentBaseAddress, 16));
            if (base != 0) {
                Widgets::MemoryViewerWidget::HighlightInfo info;
                QString rawTitle = it->title;
                static const QRegularExpression sizeTagRegex("^\\s*\\[([^\\]]+)\\]\\s*");
                auto match = sizeTagRegex.match(rawTitle);

                uint32_t varSize = 4;
                if (match.hasMatch()) {
                    QString tag = match.captured(1).trimmed().toLower();
                    if (tag.startsWith("8-bit") || tag == "8bit" || tag == "byte" || tag.startsWith("bit") || tag.contains("bitflag") ||
                        tag == "lower4" || tag == "upper4") {
                        varSize = 1;
                    } else if (tag.startsWith("16-bit") || tag == "16bit" || tag == "short") {
                        varSize = 2;
                    } else if (tag.startsWith("24-bit") || tag == "24bit") {
                        varSize = 3;
                    } else if (tag.startsWith("64-bit") || tag == "64bit" || tag.contains("double")) {
                        varSize = 8;
                    } else if (tag.startsWith("32-bit") || tag == "32bit" || tag.contains("float") || tag.contains("pointer")) {
                        varSize = 4;
                    }
                }

                QString cleanName = rawTitle;
                cleanName.remove(sizeTagRegex);
                cleanName = cleanName.trimmed();
                if (cleanName.isEmpty())
                    cleanName = rawTitle;

                info.name = cleanName;
                info.offset = "+0x00";
                info.label = cleanName;
                info.startAddress = base;
                info.size = varSize;
                info.isPointer = false;
                info.isChildOfActive = true;

                for (uint32_t b = 0; b < varSize; ++b) {
                    highlights[base + b] = info;
                }
            }
        }
    }

    m_hierarchyWidget->gatherHighlights(highlights, definedArrays, vtableSlotAddrs, m_currentBaseAddress, rootArr, m_snapshotMemory,
                                        m_headerComment);

    m_memoryViewer->setHighlightedAddresses(highlights);
    m_memoryViewer->setDefinedArrays(definedArrays);
    m_memoryViewer->setVTableSlotAddresses(std::move(vtableSlotAddrs));
}

bool StructureWorkspaceDialog::isRootArray(uint32_t* outSize) const {
    bool isPtr = false;
    uint32_t parsedSize = 0;
    if (parseHeaderArrayByteSize(m_headerComment, m_codeNoteEditor, &parsedSize, &isPtr, m_canonicalNoteText) && !isPtr) {
        if (outSize) {
            *outSize = parsedSize;
        }
        return true;
    }
    return false;
}

ScopeMatch StructureWorkspaceDialog::findBestScopeForAddress(uint32_t selectedAddr) {
    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    bool rootPtrIsArray = false;
    if (!rootArr) {
        uint32_t ptrArrSize = 0;
        bool isPtr = false;
        if (parseHeaderArrayByteSize(m_headerComment, m_codeNoteEditor, &ptrArrSize, &isPtr, m_canonicalNoteText) && isPtr &&
            ptrArrSize > 0) {
            rootArrSize = ptrArrSize;
            rootPtrIsArray = true;
        }
    }

    std::vector<ScopeCandidate> candidateScopes;
    m_hierarchyWidget->collectScopes(candidateScopes, m_currentBaseAddress, m_snapshotMemory, rootArr);
    m_hierarchyWidget->collectDynamicArrayScopes(candidateScopes, m_currentBaseAddress, m_snapshotMemory, rootArr);

    void* preferredScope = nullptr;
    if (QTreeWidgetItem* sel = m_hierarchyWidget->currentItem()) {
        if (m_hierarchyWidget->isPointerItem(sel) || m_hierarchyWidget->isInlineArrayItem(sel) || m_hierarchyWidget->isArrayItem(sel)) {
            preferredScope = sel;
        } else if (sel->parent()) {
            preferredScope = sel->parent();
        }
    }

    return StructureAnalyzer::findBestScopeForAddress(selectedAddr, m_currentBaseAddress, candidateScopes, m_manager, m_snapshotMemory,
                                                      rootArr, rootArrSize, rootPtrIsArray, preferredScope);
}

void StructureWorkspaceDialog::updateOffsetPreview() {
    auto match = findBestScopeForAddress(m_currentViewerSelectedAddress);
    m_hierarchyWidget->updateOffsetPreview(m_currentViewerSelectedAddress, match, m_headerComment);
}

QString StructureWorkspaceDialog::suggestDefaultType(uint32_t address) {
    return StructureAnalyzer::suggestDefaultType(address, m_manager, m_snapshotMemory);
}

void StructureWorkspaceDialog::onAddVariableClicked() {
    if (m_currentViewerSelectedAddress == 0)
        return;

    // Align address based on current active view mode
    uint32_t alignedAddr = m_currentViewerSelectedAddress;
    auto mode = m_memoryViewer->getViewMode();
    if (mode == Widgets::MemoryViewerWidget::ViewMode::Mode32Bit || mode == Widgets::MemoryViewerWidget::ViewMode::Mode32BitBE ||
        mode == Widgets::MemoryViewerWidget::ViewMode::ModeFloat || mode == Widgets::MemoryViewerWidget::ViewMode::ModeFloatBE) {
        alignedAddr &= ~3U;
    } else if (mode == Widgets::MemoryViewerWidget::ViewMode::Mode16Bit) {
        alignedAddr &= ~1U;
    }

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    // Check if this address corresponds to an existing documented variable
    QTreeWidgetItem* existingItem = m_hierarchyWidget->findItemForAddress(alignedAddr, m_currentBaseAddress, m_snapshotMemory, rootArr);
    if (!existingItem && alignedAddr != m_currentViewerSelectedAddress) {
        existingItem = m_hierarchyWidget->findItemForAddress(m_currentViewerSelectedAddress, m_currentBaseAddress, m_snapshotMemory, rootArr);
    }

    if (existingItem && !m_hierarchyWidget->isPointerItem(existingItem) && !m_hierarchyWidget->isInlineArrayItem(existingItem)) {
        QTreeWidgetItem* editTarget = m_hierarchyWidget->isTemplateInheritedItem(existingItem)
                                          ? m_hierarchyWidget->getTemplateSourceItem(existingItem)
                                          : existingItem;
        if (!editTarget)
            editTarget = existingItem;

        QTreeWidgetItem* meta = m_hierarchyWidget->getTwinItem(editTarget);
        QString existingType = meta ? meta->text(StructureHierarchyWidget::META_COL_SIZE).trimmed() : "";
        if (existingType.isEmpty()) {
            existingType = "32-bit";
        }
        QString existingName = editTarget->text(0).trimmed();
        QString scopeDisplay = editTarget->parent() ? editTarget->parent()->text(0) : "Root";
        int32_t existingOff = editTarget->data(2, Qt::UserRole).isValid() ? editTarget->data(2, Qt::UserRole).toInt()
                                                                          : editTarget->data(1, Qt::UserRole).toInt();

        AddVariableDialog dialog(existingType, existingName, scopeDisplay, existingOff, true, this);
        if (dialog.exec() != QDialog::Accepted)
            return;

        QString desc = dialog.getFullDescription();
        if (desc.trimmed().isEmpty())
            return;

        pushUndoSnapshot("Edit Variable", m_currentBaseAddress, m_canonicalNoteText);

        m_hierarchyWidget->updateNodeDescription(existingItem, desc.trimmed());
        m_hierarchyWidget->applyArrayTemplates(m_headerComment);
        m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
        syncTreeToCodeNoteText();
        updateMemoryHighlights();

        showStatusMessage(QString("Variable updated: %1").arg(desc.trimmed()));
        return;
    }

    auto match = findBestScopeForAddress(alignedAddr);
    if (!match.isValid) {
        QMessageBox::warning(this, "Structure Placement", "Selected address does not fall within any active pointer scope.");
        return;
    }

    // Determine suggested data type based on active memory view mode and memory heuristics
    QString defaultType = "32-bit";
    if (mode == Widgets::MemoryViewerWidget::ViewMode::ModeFloat) {
        defaultType = "Float";
    } else if (mode == Widgets::MemoryViewerWidget::ViewMode::ModeFloatBE) {
        defaultType = "Float BE";
    } else if (mode == Widgets::MemoryViewerWidget::ViewMode::Mode16Bit) {
        defaultType = "16-bit";
    } else if (mode == Widgets::MemoryViewerWidget::ViewMode::Mode8Bit) {
        defaultType = "8-bit";
    } else if (mode == Widgets::MemoryViewerWidget::ViewMode::Mode32BitBE) {
        defaultType = "32-bit BE";
    } else {
        QString suggested = suggestDefaultType(alignedAddr);
        if (suggested.contains("Float", Qt::CaseInsensitive)) {
            defaultType = "Float";
        } else if (suggested.contains("16-bit", Qt::CaseInsensitive)) {
            defaultType = "16-bit";
        } else if (suggested.contains("8-bit", Qt::CaseInsensitive)) {
            defaultType = "8-bit";
        } else if (m_manager && m_manager->getRetroAchievementsPrefix() == "G") {
            defaultType = "32-bit BE";
        }
    }

    auto* scopeNode = static_cast<QTreeWidgetItem*>(match.scopeIdentifier);
    QString scopeDisplay = scopeNode ? scopeNode->text(0) : "Root";
    AddVariableDialog dialog(defaultType, "Variable", scopeDisplay, match.offset, false, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString desc = dialog.getFullDescription();
    if (desc.trimmed().isEmpty())
        return;

    int32_t finalOffset = dialog.hasCustomOffset() ? dialog.getOffset() : match.offset;
    bool isArrElem = match.isArrayScope || (scopeNode && m_hierarchyWidget->isArrayItem(scopeNode));
    pushUndoSnapshot("Add Variable", m_currentBaseAddress, m_canonicalNoteText);

    m_hierarchyWidget->insertNodeInScope(scopeNode, finalOffset, desc.trimmed(), isArrElem);

    m_hierarchyWidget->applyArrayTemplates(m_headerComment);
    m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
    syncTreeToCodeNoteText();
    updateMemoryHighlights();

    QString offsetHex = QString("%1").arg(std::abs(finalOffset), 2, 16, QChar('0')).toUpper();
    QString prefix = match.isArrayScope ? "|" : ((finalOffset < 0) ? "-" : "+");
    showStatusMessage(QString("Variable added: %1 at offset %2%3").arg(desc.trimmed(), prefix, "0x" + offsetHex));
}

void StructureWorkspaceDialog::onAddPointerClicked() {
    if (m_currentViewerSelectedAddress == 0)
        return;

    // Pointers are always 4-byte aligned on target platforms
    uint32_t alignedAddr = m_currentViewerSelectedAddress & ~3U;

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    // Check if this address corresponds to an existing documented pointer (never hijack an unrelated selected tree node)
    QTreeWidgetItem* existingItem = m_hierarchyWidget->findItemForAddress(alignedAddr, m_currentBaseAddress, m_snapshotMemory, rootArr);
    if (!existingItem) {
        QTreeWidgetItem* cur = m_hierarchyWidget->currentItem();
        if (cur && m_hierarchyWidget->isPointerItem(cur) && !m_hierarchyWidget->isTemplateInheritedItem(cur)) {
            uint32_t curAddr = m_hierarchyWidget->resolveNodeAddress(cur, m_currentBaseAddress, m_snapshotMemory, rootArr);
            if (curAddr == alignedAddr) {
                existingItem = cur;
            }
        }
    }

    uint32_t dwordVal = 0;
    auto valOpt = StructureAnalyzer::readMemoryDword(alignedAddr, m_manager, m_snapshotMemory);
    if (valOpt.has_value()) {
        dwordVal = valOpt.value();
    }

    QString defaultPtrDesc = m_manager ? m_manager->getPlatformPointerTypeDescription(dwordVal) : "[32-bit] Pointer";

    if (existingItem && m_hierarchyWidget->isPointerItem(existingItem)) {
        // Edit existing documented pointer in-place without duplicating
        QTreeWidgetItem* meta = m_hierarchyWidget->getTwinItem(existingItem);
        if (meta) {
            QString existingSize = meta->text(StructureHierarchyWidget::META_COL_SIZE).trimmed();
            if (!existingSize.isEmpty()) {
                if (existingSize.contains("Pointer", Qt::CaseInsensitive)) {
                    defaultPtrDesc = QString("[%1]").arg(existingSize);
                } else {
                    defaultPtrDesc = QString("[%1] Pointer").arg(existingSize);
                }
            }
        }

        QString currentName = existingItem->text(0).trimmed();
        if (currentName.startsWith("Pointer to ", Qt::CaseInsensitive)) {
            currentName = currentName.mid(11).trimmed();
        } else if (currentName.compare("Pointer", Qt::CaseInsensitive) == 0) {
            currentName = "Pointer";
        }

        QString scopeDisplay = existingItem->parent() ? existingItem->parent()->text(0) : "Root";
        int32_t existingOff = existingItem->data(2, Qt::UserRole).isValid() ? existingItem->data(2, Qt::UserRole).toInt()
                                                                             : existingItem->data(1, Qt::UserRole).toInt();

        AddPointerDialog dialog(currentName, scopeDisplay, existingOff, true, this);
        if (dialog.exec() != QDialog::Accepted)
            return;

        QString ptrDesc = dialog.getFullDescription(defaultPtrDesc);
        if (ptrDesc.trimmed().isEmpty())
            return;

        pushUndoSnapshot("Edit Pointer", m_currentBaseAddress, m_canonicalNoteText);

        m_hierarchyWidget->updateNodeDescription(existingItem, ptrDesc.trimmed());
        m_hierarchyWidget->applyArrayTemplates(m_headerComment);
        m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
        syncTreeToCodeNoteText();
        updateMemoryHighlights();

        showStatusMessage(QString("Pointer updated: %1").arg(ptrDesc.trimmed()));
        return;
    }

    auto match = findBestScopeForAddress(alignedAddr);
    if (!match.isValid) {
        QMessageBox::warning(this, "Structure Placement", "Selected address does not fall within any active pointer scope.");
        return;
    }

    auto* scopeNode = static_cast<QTreeWidgetItem*>(match.scopeIdentifier);
    QString scopeDisplay = scopeNode ? scopeNode->text(0) : "Root";
    QString initialPtrName = (existingItem && !existingItem->text(0).trimmed().isEmpty()) ? existingItem->text(0).trimmed() : "Pointer";
    AddPointerDialog dialog(initialPtrName, scopeDisplay, match.offset, false, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString ptrDesc = dialog.getFullDescription(defaultPtrDesc);
    if (ptrDesc.trimmed().isEmpty())
        return;

    int32_t finalOffset = dialog.hasCustomOffset() ? dialog.getOffset() : match.offset;
    bool isArrElem = match.isArrayScope || (scopeNode && m_hierarchyWidget->isArrayItem(scopeNode));
    pushUndoSnapshot("Add Pointer", m_currentBaseAddress, m_canonicalNoteText);

    m_hierarchyWidget->insertNodeInScope(scopeNode, finalOffset, ptrDesc.trimmed(), isArrElem);

    m_hierarchyWidget->applyArrayTemplates(m_headerComment);
    m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
    syncTreeToCodeNoteText();
    updateMemoryHighlights();

    QString offsetHex = QString("%1").arg(std::abs(finalOffset), 2, 16, QChar('0')).toUpper();
    QString prefix = match.isArrayScope ? "|" : ((finalOffset < 0) ? "-" : "+");

    // Directly navigate into the new pointer's target in RAM
    if (valOpt.has_value() && m_manager &&
        (m_manager->isValidPointerTarget(valOpt.value()) || m_manager->isValidPointerTarget(valOpt.value() & ~3U))) {
        uint32_t nativeTarget = m_manager->unnormalizeAddress(QString::number(valOpt.value(), 16));
        navigateToAddress(nativeTarget);
        QString targetStr = m_manager ? m_manager->formatDisplayAddress(nativeTarget) : QString::number(nativeTarget, 16).toUpper();
        showStatusMessage(
            QString("Pointer added: %1 at offset %2%3 -> Target: 0x%4").arg(ptrDesc.trimmed(), prefix, "0x" + offsetHex, targetStr));
    } else {
        showStatusMessage(QString("Pointer added: %1 at offset %2%3").arg(ptrDesc.trimmed(), prefix, "0x" + offsetHex));
    }
}

void StructureWorkspaceDialog::onManageDescriptionsClicked() {
    QList<QTreeWidgetItem*> selected = m_hierarchyWidget->selectedItemsInOrder();
    auto* current = m_hierarchyWidget->currentItem();
    if (selected.isEmpty() && current) {
        selected.append(current);
    }
    if (selected.isEmpty()) {
        showStatusMessage("Please select a variable in the Structure Hierarchy.");
        return;
    }

    QList<QTreeWidgetItem*> targetItems;
    for (auto* item : selected) {
        QTreeWidgetItem* targetItem = m_hierarchyWidget->isTemplateInheritedItem(item)
                                          ? m_hierarchyWidget->getTemplateSourceItem(item)
                                          : item;
        if (!targetItem || targetItems.contains(targetItem))
            continue;

        auto* meta = static_cast<QTreeWidgetItem*>(targetItem->data(0, Qt::UserRole + 10).value<void*>());
        QString sizeTag = meta ? meta->text(StructureHierarchyWidget::META_COL_SIZE) : "8-bit";

        if (targetItem->childCount() > 0 || targetItem->text(0).contains("Pointer", Qt::CaseInsensitive) ||
            sizeTag.contains("Pointer", Qt::CaseInsensitive)) {
            continue;
        }
        targetItems.append(targetItem);
    }

    if (targetItems.isEmpty()) {
        showStatusMessage("Value descriptions can only be attached to variables, not pointers.");
        return;
    }

    QTreeWidgetItem* refItem = targetItems.first();
    if (current) {
        QTreeWidgetItem* curTarget = m_hierarchyWidget->isTemplateInheritedItem(current)
                                         ? m_hierarchyWidget->getTemplateSourceItem(current)
                                         : current;
        if (curTarget && targetItems.contains(curTarget)) {
            refItem = curTarget;
        }
    }

    QString labelName = (targetItems.size() > 1) ? QString("%1 variables").arg(targetItems.size()) : refItem->text(0);
    QStringList initialNotes = refItem->data(0, Qt::UserRole + 2).toStringList();

    EditValueDescriptionsDialog dialog(labelName, initialNotes, this);
    if (dialog.exec() == QDialog::Accepted) {
        pushUndoSnapshot("Edit Value Descriptions", m_currentBaseAddress, m_canonicalNoteText);
        QStringList updatedDescriptions = dialog.getDescriptions();
        for (auto* targetItem : targetItems) {
            targetItem->setData(0, Qt::UserRole + 2, updatedDescriptions);
            targetItem->setToolTip(0, updatedDescriptions.join("\n"));
        }

        onTreeDataChanged();
        if (targetItems.size() > 1) {
            showStatusMessage(QString("Updated %1 value description(s) across %2 variable(s).")
                                  .arg(updatedDescriptions.size())
                                  .arg(targetItems.size()));
        } else {
            showStatusMessage(QString("Updated %1 value description(s) for '%2'").arg(updatedDescriptions.size()).arg(refItem->text(0)));
        }
    }
}

void StructureWorkspaceDialog::onLocateInHierarchyClicked() {
    if (m_currentViewerSelectedAddress == 0 || !m_manager)
        return;

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);

    bool found = m_hierarchyWidget->locateAndSelectAddress(m_currentViewerSelectedAddress, m_currentBaseAddress,
                                                           m_snapshotMemory, rootArr);
    if (found) {
        auto* item = m_hierarchyWidget->currentItem();
        QString name = item ? item->text(0) : "Variable";
        QString addrStr = m_manager->formatDisplayAddress(m_currentViewerSelectedAddress);
        showStatusMessage(QString("Located '%1' (0x%2) in Structure Hierarchy").arg(name, addrStr));
    } else {
        uint32_t base = m_manager->unnormalizeAddress(QString::number(m_currentBaseAddress, 16));
        if (m_currentViewerSelectedAddress == base) {
            showStatusMessage("Selected address is the Root Base Pointer.");
        } else {
            showStatusMessage("Address is not a documented node in the Structure Hierarchy.");
        }
    }
}

void StructureWorkspaceDialog::onRemoveNodeClicked() {
    // Collect all selected items in hierarchy order
    auto selected = m_hierarchyWidget->selectedItemsInOrder();
    if (selected.isEmpty()) {
        auto* current = m_hierarchyWidget->currentItem();
        if (current) {
            selected.append(current);
        }
    }
    if (selected.isEmpty())
        return;

    // Filter out items whose ancestor is also selected to avoid double-deletion, and skip inherited template children
    QList<QTreeWidgetItem*> itemsToDelete;
    bool skippedInherited = false;
    for (auto* item : selected) {
        if (m_hierarchyWidget->isTemplateInheritedItem(item)) {
            skippedInherited = true;
            continue;
        }
        bool hasSelectedAncestor = false;
        for (auto* p = item->parent(); p != nullptr; p = p->parent()) {
            if (selected.contains(p)) {
                hasSelectedAncestor = true;
                break;
            }
        }
        if (!hasSelectedAncestor) {
            itemsToDelete.append(item);
        }
    }

    if (itemsToDelete.isEmpty()) {
        if (skippedInherited) {
            showStatusMessage("Inherited from array template — remove nodes under the [Array] template instead.");
        }
        return;
    }

    pushUndoSnapshot("Remove Node(s)", m_currentBaseAddress, m_canonicalNoteText);

    int countDeleted = itemsToDelete.size();
    for (auto* item : itemsToDelete) {
        QTreeWidgetItem* meta = m_hierarchyWidget->getTwinItem(item);
        delete item;
        if (meta) {
            delete meta;
        }
    }

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    m_hierarchyWidget->applyArrayTemplates(m_headerComment);
    m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
    updateOffsetPreview();
    syncTreeToCodeNoteText();
    updateMemoryHighlights();
    updateHierarchyActionStates();

    showStatusMessage(QString("Removed %1 node(s) from structure hierarchy").arg(countDeleted));
}

void StructureWorkspaceDialog::onTreeDataChanged() {
    if (m_hasPendingUndoSnapshot) {
        pushUndoSnapshot(m_pendingMutationLabel, m_pendingUndoSnapshot.address, m_pendingUndoSnapshot.noteText);
        m_hasPendingUndoSnapshot = false;
    }

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    m_hierarchyWidget->applyArrayTemplates(m_headerComment);
    m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
    updateOffsetPreview();
    syncTreeToCodeNoteText();
    updateMemoryHighlights();
    updateHierarchyActionStates();
}

void StructureWorkspaceDialog::onToggleCodeNotePanelClicked() {
    QList<int> sizes = m_mainSplitter->sizes();
    if (sizes.size() < 3)
        return;

    int contentW32 = m_memoryViewer ? m_memoryViewer->getContentWidth32Bit() : 485;

    if (sizes[2] > 0) {
        m_lastCodeNotePanelWidth = sizes[2];
        m_codeNoteEditor->setMinimumWidth(0);
        sizes[2] = 0;
        // Distribute available space to Panel 0 while strictly locking Panel 1 to fixed content width
        int totalAvailable = m_mainSplitter->width() - m_mainSplitter->handleWidth() * 2;
        sizes[0] = std::max(280, totalAvailable - contentW32);
        sizes[1] = contentW32;
        m_mainSplitter->setSizes(sizes);
        m_savedCodeNotePanelVisible = false;
        m_savedPanelCodeNoteWidth = 0;
        m_savedPanelHierarchyWidth = sizes[0];
        m_addressBar->setCodeNotePanelButtonChecked(false);
        showStatusMessage("Code note panel collapsed.");
    } else {
        int restoreWidth = (m_lastCodeNotePanelWidth >= 320) ? m_lastCodeNotePanelWidth : 350;

        m_codeNoteEditor->setMinimumWidth(320);

        int totalAvailable = m_mainSplitter->width() - m_mainSplitter->handleWidth() * 2;
        int remainingForPanel0 = std::max(280, totalAvailable - contentW32 - restoreWidth);
        sizes[0] = remainingForPanel0;
        sizes[1] = contentW32;
        sizes[2] = restoreWidth;
        m_mainSplitter->setSizes(sizes);
        m_savedCodeNotePanelVisible = true;
        m_savedPanelCodeNoteWidth = restoreWidth;
        m_savedPanelHierarchyWidth = remainingForPanel0;
        m_addressBar->setCodeNotePanelButtonChecked(true);
        showStatusMessage("Code note panel expanded.");
    }
}

void StructureWorkspaceDialog::onSplitterMoved(int, int index) {
    QList<int> sizes = m_mainSplitter->sizes();
    if (sizes.size() >= 3 && !m_isLoadingSettings) {
        m_savedPanelHierarchyWidth = sizes[0];
        m_savedPanelCodeNoteWidth = sizes[2];
        m_savedCodeNotePanelVisible = (sizes[2] > 0);
    }
    if (index == 2 && sizes.size() > 2) {
        bool visible = (sizes[2] > 0);
        if (visible) {
            m_lastCodeNotePanelWidth = sizes[2];
            m_codeNoteEditor->setMinimumWidth(320);
        } else {
            m_codeNoteEditor->setMinimumWidth(0);
        }
        m_addressBar->setCodeNotePanelButtonChecked(visible);
    }
}

void StructureWorkspaceDialog::pushUndoSnapshot(const QString& label, uint32_t address, const QString& beforeNoteText) {
    if (address == 0)
        return;
    if (!m_undoStack.empty() && m_undoStack.back().address == address && m_undoStack.back().noteText == beforeNoteText)
        return;
    m_redoStack.clear();
    m_undoStack.push_back({address, beforeNoteText, label});
    if (m_undoStack.size() > MAX_UNDO_HISTORY) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_hierarchyWidget->setUndoRedoState(!m_undoStack.empty(), !m_redoStack.empty());
}

void StructureWorkspaceDialog::onUndoRequested() {
    if (m_undoStack.empty())
        return;
    NoteUndoSnapshot target = m_undoStack.back();
    m_undoStack.pop_back();

    QString curText = (target.address == m_currentBaseAddress) ? m_canonicalNoteText : QString();
    if (target.address != m_currentBaseAddress) {
        auto it =
            std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == target.address; });
        if (it != m_gameData.notes.end())
            curText = it->noteText;
    }
    m_redoStack.push_back({target.address, curText, target.label});
    m_hierarchyWidget->setUndoRedoState(!m_undoStack.empty(), !m_redoStack.empty());

    updateNoteFromCanonicalText(target.address, target.noteText);
    selectAddressInUI(target.address, false);
    showStatusMessage(QString("Undo: %1").arg(target.label.isEmpty() ? "Action" : target.label));
}

void StructureWorkspaceDialog::onRedoRequested() {
    if (m_redoStack.empty())
        return;
    NoteUndoSnapshot target = m_redoStack.back();
    m_redoStack.pop_back();

    QString curText = (target.address == m_currentBaseAddress) ? m_canonicalNoteText : QString();
    if (target.address != m_currentBaseAddress) {
        auto it =
            std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == target.address; });
        if (it != m_gameData.notes.end())
            curText = it->noteText;
    }
    m_undoStack.push_back({target.address, curText, target.label});
    m_hierarchyWidget->setUndoRedoState(!m_undoStack.empty(), !m_redoStack.empty());

    updateNoteFromCanonicalText(target.address, target.noteText);
    selectAddressInUI(target.address, false);
    showStatusMessage(QString("Redo: %1").arg(target.label.isEmpty() ? "Action" : target.label));
}

void StructureWorkspaceDialog::updateNoteFromCanonicalText(uint32_t address, const QString& newNoteText) {
    if (address == 0)
        return;
    QString normNew = newNoteText;
    normNew.replace("\r\n", "\n").replace('\r', '\n');

    auto it = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(), [&](const RaCodeNote& n) { return n.address == address; });
    if (it != m_gameData.notes.end()) {
        QString normDisk = it->diskNoteText;
        normDisk.replace("\r\n", "\n").replace('\r', '\n');
        it->noteText = normNew;
        it->title = RaStorageService::extractTitleFromNote(normNew);
        it->hasUnsavedChanges = (normNew != normDisk) || (it->isLocalOnly && normDisk.isEmpty());
        it->isModified = !it->isLocalOnly && (it->hasUnsavedChanges || (!normDisk.isEmpty() && normDisk != normNew));
        if (m_addressBar) {
            m_addressBar->updateNoteStatus(it->address, it->title, it->isLocalOnly, it->isModified, it->hasUnsavedChanges, it->noteText);
        }
    }
    if (address == m_currentBaseAddress) {
        m_canonicalNoteText = normNew;
    }
}

void StructureWorkspaceDialog::flushPendingEditorBuffer() {
    if (!m_editorDirty || m_lastSyncedAddress == 0 || !m_codeNoteEditor || m_codeNoteEditor->isUnicodeTree())
        return;
    QString rawText = m_codeNoteEditor->toPlainText();
    rawText.replace("\r\n", "\n").replace('\r', '\n');
    if (rawText != m_canonicalNoteText) {
        updateNoteFromCanonicalText(m_lastSyncedAddress, rawText);
    }
    m_editorDirty = false;
}

void StructureWorkspaceDialog::onCodeNoteTextEdited() {
    if (m_isSyncing || !m_codeNoteEditor || m_codeNoteEditor->isUnicodeTree() || m_currentBaseAddress == 0)
        return;
    QString text = m_codeNoteEditor->toPlainText();
    text.replace("\r\n", "\n").replace('\r', '\n');
    if (text == m_canonicalNoteText) {
        return;
    }
    m_editorDirty = true;
    updateNoteFromCanonicalText(m_currentBaseAddress, text);
    updateEditorStatusIndicators();
}

void StructureWorkspaceDialog::updateEditorStatusIndicators() {
    if (!m_codeNoteEditor)
        return;
    bool unsaved = false;
    auto it = std::find_if(m_gameData.notes.begin(), m_gameData.notes.end(),
                           [&](const RaCodeNote& n) { return n.address == m_currentBaseAddress; });
    if (it != m_gameData.notes.end()) {
        unsaved = it->hasUnsavedChanges;
    }
    m_codeNoteEditor->setStatusIndicators(m_codeNoteEditor->toPlainText().length(), unsaved, m_codeNoteEditor->isUnicodeTree());
}

void StructureWorkspaceDialog::updateHierarchyActionStates() {
    if (!m_hierarchyWidget)
        return;
    bool hasEntry = (m_currentBaseAddress != 0);
    bool hasViewerAddr = (m_currentViewerSelectedAddress != 0 && m_memoryViewer && m_memoryViewer->hasData());
    m_hierarchyWidget->updateActionButtonStates(hasEntry, hasViewerAddr);
}

void StructureWorkspaceDialog::onHierarchyStyleChanged() {
    if (m_isSyncing || !m_codeNoteEditor)
        return;

    const bool useUnicode = m_codeNoteEditor->isUnicodeTree();
    const bool indentDesc = m_codeNoteEditor->isIndentDescriptions();

    m_isSyncing = true;
    if (useUnicode) {
        QString hdr;
        auto parsed = CodeNoteHierarchyEngine::parseLinesToTree(m_canonicalNoteText.split(QRegularExpression("[\r\n]+")), hdr);
        auto merged = CodeNoteHierarchyEngine::mergeTree(parsed);
        QString preview = CodeNoteHierarchyEngine::rebuildTextFromTree(
            merged, 0, true, indentDesc, hdr, {}, 0, DataModels::GlobalSettings::codeNoteSuffix,
            DataModels::GlobalSettings::codeNoteAutoPopulatePointers,
            m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer", DataModels::GlobalSettings::codeNotePrefix);
        m_codeNoteEditor->setPlainText(preview.trimmed());
        m_codeNoteEditor->setReadOnly(true);
    } else {
        m_codeNoteEditor->setReadOnly(false);
        if (!m_canonicalNoteText.trimmed().isEmpty() && m_currentBaseAddress != 0) {
            QString hdr;
            auto parsed = CodeNoteHierarchyEngine::parseLinesToTree(m_canonicalNoteText.split(QRegularExpression("[\r\n]+")), hdr);
            auto merged = CodeNoteHierarchyEngine::mergeTree(parsed);
            QString rebuilt = CodeNoteHierarchyEngine::rebuildTextFromTree(
                                  merged, 0, false, indentDesc, hdr, {}, 0, DataModels::GlobalSettings::codeNoteSuffix,
                                  DataModels::GlobalSettings::codeNoteAutoPopulatePointers,
                                  m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer",
                                  DataModels::GlobalSettings::codeNotePrefix)
                                  .trimmed();
            if (rebuilt != m_canonicalNoteText) {
                pushUndoSnapshot("Toggle Indent Descriptions", m_currentBaseAddress, m_canonicalNoteText);
                updateNoteFromCanonicalText(m_currentBaseAddress, rebuilt);
            }
        }
        m_codeNoteEditor->setPlainText(m_canonicalNoteText);
    }
    m_isSyncing = false;
    updateEditorStatusIndicators();
}

void StructureWorkspaceDialog::onFixHierarchyClicked() {
    if (m_isSyncing || !m_codeNoteEditor)
        return;
    m_isSyncing = true;

    const bool useUnicode = m_codeNoteEditor->isUnicodeTree();
    QString text = useUnicode ? m_canonicalNoteText.trimmed() : m_codeNoteEditor->toPlainText().trimmed();
    if (text.isEmpty()) {
        m_hierarchyWidget->clearTree();
        m_headerComment.clear();
        m_isSyncing = false;
        showStatusMessage("Cleared structure hierarchy.");
        return;
    }

    QString beforeCanonical = m_canonicalNoteText;

    m_headerComment.clear();
    QStringList lines = text.split(QRegularExpression("[\r\n]+"));
    bool indentDesc = m_codeNoteEditor->isIndentDescriptions();

    auto parsedTree = CodeNoteHierarchyEngine::parseLinesToTree(lines, m_headerComment);
    auto mergedTree = CodeNoteHierarchyEngine::mergeTree(parsedTree);

    QString delimiter = DataModels::GlobalSettings::codeNoteSuffix;
    bool autoPopulate = DataModels::GlobalSettings::codeNoteAutoPopulatePointers;
    QString ptrTemplate = m_manager ? m_manager->getPlatformPointerTypeDescription() : "[32-bit] Pointer";
    QString indentPrefix = DataModels::GlobalSettings::codeNotePrefix;

    // Inspect and correct top-level header pointer declarations while retaining user descriptions
    m_headerComment = CodeNoteHelper::formatHeaderComment(m_headerComment, ptrTemplate);

    QString canonicalFixed = CodeNoteHierarchyEngine::rebuildTextFromTree(mergedTree, 0, false, indentDesc, m_headerComment, {}, 0,
                                                                          delimiter, autoPopulate, ptrTemplate, indentPrefix)
                                 .trimmed();
    if (canonicalFixed != beforeCanonical && m_currentBaseAddress != 0) {
        pushUndoSnapshot("Fix Hierarchy", m_currentBaseAddress, beforeCanonical);
    }
    updateNoteFromCanonicalText(m_currentBaseAddress, canonicalFixed);

    if (useUnicode) {
        QString unicodePreview = CodeNoteHierarchyEngine::rebuildTextFromTree(mergedTree, 0, true, indentDesc, m_headerComment, {}, 0,
                                                                              delimiter, autoPopulate, ptrTemplate, indentPrefix)
                                     .trimmed();
        m_codeNoteEditor->setPlainText(unicodePreview);
        m_codeNoteEditor->setReadOnly(true);
    } else {
        m_codeNoteEditor->setPlainText(canonicalFixed);
        m_codeNoteEditor->setReadOnly(false);
    }

    m_hierarchyWidget->populateFromNodes(mergedTree, m_headerComment);

    uint32_t rootArrSize = 0;
    bool rootArr = isRootArray(&rootArrSize);
    m_hierarchyWidget->recalculateTreeAddresses(m_currentBaseAddress, m_snapshotMemory, rootArr);
    updateOffsetPreview();
    updateMemoryHighlights();
    updateEditorStatusIndicators();
    updateHierarchyActionStates();

    m_isSyncing = false;

    showStatusMessage(QString("Hierarchy fixed and reformatted (%1 top-level node(s)).").arg(mergedTree.size()));
}

void StructureWorkspaceDialog::syncTreeToCodeNoteText() {
    if (m_isSyncing || !m_codeNoteEditor)
        return;
    m_isSyncing = true;

    bool useUnicode = m_codeNoteEditor->isUnicodeTree();
    bool indentDesc = m_codeNoteEditor->isIndentDescriptions();
    QString canonicalNew = m_hierarchyWidget->generateCodeNoteFromTree(false, indentDesc, m_headerComment).trimmed();
    updateNoteFromCanonicalText(m_currentBaseAddress, canonicalNew);

    if (useUnicode) {
        QString previewText = m_hierarchyWidget->generateCodeNoteFromTree(true, indentDesc, m_headerComment).trimmed();
        m_codeNoteEditor->setPlainText(previewText);
        m_codeNoteEditor->setReadOnly(true);
    } else if (m_codeNoteEditor->toPlainText() != canonicalNew) {
        int cursorPos = m_codeNoteEditor->getCursorPosition();
        m_codeNoteEditor->setPlainText(canonicalNew);
        m_codeNoteEditor->setCursorPosition(cursorPos);
    }

    updateEditorStatusIndicators();
    m_isSyncing = false;
}

void StructureWorkspaceDialog::loadWorkspaceSettings() {
    m_isLoadingSettings = true;

    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DissectStructure");

    int savedWidth = std::max(settings.value("windowWidth", DEFAULT_WINDOW_WIDTH).toInt(), DEFAULT_WINDOW_WIDTH);
    int savedHeight = std::max(settings.value("windowHeight", DEFAULT_WINDOW_HEIGHT).toInt(), DEFAULT_WINDOW_HEIGHT);
    bool isMax = settings.value("isMaximized", false).toBool();

    resize(savedWidth, savedHeight);
    if (settings.contains("windowX") && settings.contains("windowY")) {
        bool okX = false, okY = false;
        int savedX = settings.value("windowX").toInt(&okX);
        int savedY = settings.value("windowY").toInt(&okY);
        if (okX && okY) {
            QSize targetSize(savedWidth, savedHeight);
            QPoint targetPos(savedX, savedY);
            QRect targetRect(targetPos, targetSize);
            bool onScreen = false;
            for (QScreen* screen : QGuiApplication::screens()) {
                if (screen != nullptr && screen->availableGeometry().intersects(targetRect)) {
                    onScreen = true;
                    break;
                }
            }
            if (!onScreen && QGuiApplication::primaryScreen() != nullptr) {
                QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
                int maxX = std::max(avail.left(), avail.right() - targetSize.width());
                int maxY = std::max(avail.top(), avail.bottom() - targetSize.height());
                targetPos = QPoint(std::clamp(targetPos.x(), avail.left(), maxX), std::clamp(targetPos.y(), avail.top(), maxY));
            }
            move(targetPos);
        }
    }
    m_lastNormalGeometry = geometry();

    // Defer showMaximized() to MainWindow::onStructureWorkspaceClicked() so show() does not reset it
    m_startMaximized = isMax;
    m_isEffectivelyMaximized = isMax;

    m_lastCodeNotePanelWidth = settings.value("lastCodeNotePanelWidth", 350).toInt();
    if (m_lastCodeNotePanelWidth < 320) {
        m_lastCodeNotePanelWidth = 350;
    }

    bool panelVisible = settings.value("codeNotePanelVisible", true).toBool();
    int hWidth = std::max(280, settings.value("panelHierarchyWidth", 380).toInt());
    int cWidth = panelVisible ? std::max(320, settings.value("panelCodeNoteWidth", 350).toInt()) : 0;

    m_savedPanelHierarchyWidth = hWidth;
    m_savedPanelCodeNoteWidth = cWidth;
    m_savedCodeNotePanelVisible = panelVisible;
    m_codeNoteEditor->setMinimumWidth(panelVisible ? 320 : 0);

    QString savedModeText = settings.value("viewModeText", "").toString();
    if (!savedModeText.isEmpty() && m_viewModeCombo) {
        int idx = m_viewModeCombo->findText(savedModeText);
        if (idx != -1) {
            m_viewModeCombo->blockSignals(true);
            m_viewModeCombo->setCurrentIndex(idx);
            m_viewModeCombo->blockSignals(false);
        }
    } else {
        int viewModeId = settings.value("viewMode", 2).toInt();
        if (m_viewModeCombo && viewModeId >= 0 && viewModeId < m_viewModeCombo->count()) {
            m_viewModeCombo->blockSignals(true);
            m_viewModeCombo->setCurrentIndex(viewModeId);
            m_viewModeCombo->blockSignals(false);
        }
    }
    onViewModeChanged();

    int reqW = m_memoryViewer
                   ? std::max(m_memoryViewer->getContentWidth32Bit(), m_memoryViewer->getContentWidthForMode(m_memoryViewer->getViewMode()))
                   : 485;
    m_middleContainer->setFixedWidth(reqW);
    static_cast<LockedCenterSplitter*>(m_mainSplitter)->setFixedCenterWidth(reqW);
    m_mainSplitter->setSizes({hWidth, reqW, cWidth});

    int floatModeId = settings.value("floatDisplayMode", 0).toInt();
    if (m_floatDisplayCombo && floatModeId >= 0 && floatModeId < m_floatDisplayCombo->count()) {
        m_floatDisplayCombo->blockSignals(true);
        m_floatDisplayCombo->setCurrentIndex(floatModeId);
        m_floatDisplayCombo->blockSignals(false);
        onFloatDisplayModeChanged();
    }

    bool useUnicode = settings.value("useUnicodeTree", false).toBool();
    if (!settings.contains("useUnicodeTree") && settings.contains("hierarchyStyle")) {
        useUnicode = settings.value("hierarchyStyle").toString().startsWith("Unicode Tree", Qt::CaseInsensitive);
    }
    m_codeNoteEditor->setUnicodeTree(useUnicode);
    m_codeNoteEditor->setIndentDescriptions(settings.value("indentDescriptions", true).toBool());

    if (m_hierarchyWidget) {
        m_hierarchyWidget->setHexMode(settings.value("hierarchyHexMode", true).toBool());
    }

    m_addressBar->setCodeNotePanelButtonChecked(panelVisible);

    settings.endGroup();

    m_isLoadingSettings = false;
}

void StructureWorkspaceDialog::saveWorkspaceSettings() {
    if (m_isLoadingSettings)
        return;

    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DissectStructure");

    // Save window geometry and state as clean integers
    const bool saveMax = isMaximized() || (isMinimized() && m_wasMaximizedBeforeMinimize) || m_isEffectivelyMaximized;
    settings.setValue("isMaximized", saveMax);

    QRect normalRect = m_lastNormalGeometry.isValid() ? m_lastNormalGeometry : geometry();
    settings.setValue("windowX", normalRect.x());
    settings.setValue("windowY", normalRect.y());
    settings.setValue("windowWidth", std::max(normalRect.width(), DEFAULT_WINDOW_WIDTH));
    settings.setValue("windowHeight", std::max(normalRect.height(), DEFAULT_WINDOW_HEIGHT));

    // Save splitter panel sizes as clean integers
    QList<int> sizes = m_mainSplitter->sizes();
    if (sizes.size() >= 3 && (sizes[0] + sizes[1] + sizes[2]) > 0) {
        settings.setValue("panelHierarchyWidth", sizes[0]);
        settings.setValue("panelMemoryViewWidth", sizes[1]);
        settings.setValue("panelCodeNoteWidth", sizes[2]);
        settings.setValue("codeNotePanelVisible", sizes[2] > 0);
    } else {
        settings.setValue("panelHierarchyWidth", m_savedPanelHierarchyWidth);
        settings.setValue("panelCodeNoteWidth", m_savedPanelCodeNoteWidth);
        settings.setValue("codeNotePanelVisible", m_savedCodeNotePanelVisible);
    }

    settings.setValue("lastCodeNotePanelWidth", m_lastCodeNotePanelWidth);

    settings.setValue("viewMode", m_viewModeCombo ? m_viewModeCombo->currentIndex() : 2);
    settings.setValue("viewModeText", m_viewModeCombo ? m_viewModeCombo->currentText() : "32-bit");
    settings.setValue("floatDisplayMode", m_floatDisplayCombo ? m_floatDisplayCombo->currentIndex() : 0);

    settings.setValue("useUnicodeTree", m_codeNoteEditor->isUnicodeTree());
    settings.setValue("indentDescriptions", m_codeNoteEditor->isIndentDescriptions());
    if (m_hierarchyWidget) {
        settings.setValue("hierarchyHexMode", m_hierarchyWidget->isHexMode());
    }

    settings.endGroup();
}

} // namespace PointerFinder2::UI

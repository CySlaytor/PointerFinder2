#pragma once

#include "CodeNoteEditorWidget.h"
#include "Core/CodeNotes/CodeNoteHierarchyEngine.h"
#include "Core/Storage/RaStorageService.h"
#include "Core/Structure/StructureAnalyzer.h"
#include "DissectAddressBar.h"
#include "Emulators/IEmulatorManager.h"
#include "Models/PointerPath.h"
#include "StructureHierarchyWidget.h"
#include "UI/Dialogs/CloneStrideDialog.h"
#include "UI/Dialogs/NewAddressDialog.h"
#include "UI/Widgets/MemoryViewerWidget.h"

#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRect>
#include <QSplitter>
#include <QStatusBar>

#include <cstdint>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace PointerFinder2::UI {

// A standalone workspace dialog integrating an intelligent, scope-aware pointer structure editor
// with a PCSX2-styled read-only memory viewer, eliminating manual offset calculations and level management.
class StructureWorkspaceDialog : public QDialog {
    Q_OBJECT
  public:
    static constexpr int DEFAULT_WINDOW_WIDTH = 1300;
    static constexpr int DEFAULT_WINDOW_HEIGHT = 750;

    explicit StructureWorkspaceDialog(Emulators::IEmulatorManager* manager, QWidget* parent = nullptr);
    ~StructureWorkspaceDialog() override;

    void refreshMemorySnapshot();
    bool shouldStartMaximized() const { return m_startMaximized || m_isEffectivelyMaximized || m_wasMaximizedBeforeMinimize; }

  public slots:
    void showStatusMessage(const QString& message, int timeout = 0);

  protected:
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;

  private slots:
    void onAddressSelectedInViewer(uint32_t address);
    void onAddressDoubleClickedInViewer(uint32_t address);
    void onMemoryViewerContextMenu(uint32_t address, const QPoint& globalPos);
    void onDefineArrayRequested(uint32_t startAddress, uint32_t endAddress, uint32_t byteCount);
    void onAddVariableClicked();
    void onAddPointerClicked();
    void onFollowPointerClicked();
    void onFollowPointerInViewerTriggered();
    void onFollowTreePointerTargetRequested();
    void onRemoveNodeClicked();
    void onManageDescriptionsClicked();
    void onLocateInHierarchyClicked();
    void onRefreshRamClicked();
    void onGoToAddressClicked();
    void onViewModeChanged();
    void onFloatDisplayModeChanged();

    // RA Game Data & Dissection slots
    void onNewAddressClicked();
    void onCloneStrideClicked();
    void onDeleteAddressClicked();
    void onAddressSelectedFromBar(uint32_t address, bool autoNavigate);
    void onSaveUserTxtClicked();
    void onRevertServerClicked();
    void onResetClicked();

    // Clipboard copy slots for Tree & Viewer
    void onCopySelectedAsRaFormat();
    void onCopySelectedAsCodeNote();
    void onCopySelectedAddress();
    void onCopySelectedValue();

    // Dedicated clipboard copy slots for Memory Viewer
    void onCopyViewerAsRaFormat();
    void onCopyViewerAsCodeNote();
    void onCopyViewerAddress();
    void onCopyViewerValue();

    // Panel 3 & Synchronization slots
    void onToggleCodeNotePanelClicked();
    void onFixHierarchyClicked();
    void onHierarchyStyleChanged();
    void onTreeDataChanged();
    void onTreeSelectionChanged();
    void onCodeNoteTextEdited();
    void onSplitterMoved(int pos, int index);
    void onUndoRequested();
    void onRedoRequested();

  private:
    Emulators::IEmulatorManager* m_manager = nullptr;

    // UI Controls
    QSplitter* m_mainSplitter = nullptr;

    // Top Toolbar Component
    DissectAddressBar* m_addressBar = nullptr;

    // Panel 1: Structure Hierarchy Component
    StructureHierarchyWidget* m_hierarchyWidget = nullptr;

    // Panel 2: Memory Viewer
    QWidget* m_middleContainer = nullptr;
    QPushButton* m_navBackBtn = nullptr;
    QPushButton* m_navForwardBtn = nullptr;
    QLabel* m_navHistoryLabel = nullptr;
    QLineEdit* m_goToAddressEdit = nullptr;
    QPushButton* m_goToAddressBtn = nullptr;
    QPushButton* m_refreshRamBtn = nullptr;
    QLabel* m_ramStatusLabel = nullptr;

    // Memory View Mode & Float Timer Display Controls
    QWidget* m_selectorsContainer = nullptr;
    QLabel* m_viewModeLabel = nullptr;
    QComboBox* m_viewModeCombo = nullptr;
    QLabel* m_floatDisplayLabel = nullptr;
    QComboBox* m_floatDisplayCombo = nullptr;
    Widgets::MemoryViewerWidget* m_memoryViewer = nullptr;

    // Panel 3: Code Note Hierarchy Fixer Component
    CodeNoteEditorWidget* m_codeNoteEditor = nullptr;

    // Dedicated Structure Dissect Status Bar
    QStatusBar* m_statusBar = nullptr;
    QLabel* m_statusLabel = nullptr;
    QLabel* m_statusPermanentLabel = nullptr;

    using RaCodeNote = Core::RaCodeNote;
    using RaGameData = Core::RaGameData;
    using CodeNoteNode = Core::CodeNoteNode;

    RaGameData m_gameData;
    uint32_t m_currentViewerSelectedAddress = 0;
    uint32_t m_currentBaseAddress = 0;

    std::vector<uint8_t> m_snapshotMemory;

    struct NoteUndoSnapshot {
        uint32_t address = 0;
        QString noteText;
        QString label;
    };

    static constexpr size_t MAX_UNDO_HISTORY = 64;
    std::vector<NoteUndoSnapshot> m_undoStack;
    std::vector<NoteUndoSnapshot> m_redoStack;
    QString m_pendingMutationLabel;
    bool m_hasPendingUndoSnapshot = false;
    NoteUndoSnapshot m_pendingUndoSnapshot;

    uint32_t m_lastSyncedAddress = 0;
    QString m_canonicalNoteText;
    bool m_editorDirty = false;

    bool m_isSyncing = false;
    bool m_isLoadingSettings = false; // Guard to prevent premature settings overwriting during initialization
    bool m_startMaximized = false;
    bool m_isEffectivelyMaximized = false;
    bool m_wasMaximizedBeforeMinimize = false;
    bool m_hasAppliedInitialShow = false;
    QRect m_lastNormalGeometry;
    int m_savedPanelHierarchyWidth = 380;
    int m_savedPanelCodeNoteWidth = 350;
    bool m_savedCodeNotePanelVisible = true;
    int m_lastCodeNotePanelWidth = 330;
    QString m_headerComment;

    void pushUndoSnapshot(const QString& label, uint32_t address, const QString& beforeNoteText);
    void flushPendingEditorBuffer();
    void updateNoteFromCanonicalText(uint32_t address, const QString& newNoteText);
    void updateEditorStatusIndicators();
    void updateHierarchyActionStates();
    void applyCenterWidthForActiveViewMode();

    void setupLayout();
    void updateViewModeComboForEmulator();
    void loadWorkspaceSettings();
    void saveWorkspaceSettings();
    void updateStatusPermanentInfo();

    // Confirmation Dialogs
    bool confirmSaveUserTxt();
    bool confirmRevertServer();
    bool confirmReset();

    // RA Data Pipeline
    bool loadActiveGameData();
    void populateAddressDropdown(bool autoNavigate = true);
    void selectAddressInUI(uint32_t address, bool navigate = true);
    void populateTreeFromCodeNote(const QString& noteText);
    bool saveActiveNoteToUserTxt();
    void updateToolbarButtonStates();

    void navigateToAddress(uint32_t address);
    bool isRootArray(uint32_t* outSize = nullptr) const;
    Core::ScopeMatch findBestScopeForAddress(uint32_t selectedAddr);
    QString suggestDefaultType(uint32_t address);

    std::optional<DataModels::PointerPath> getPathForViewerAddress(uint32_t address) const;
    void syncTreeToCodeNoteText();
    void updateOffsetPreview();
    void updateMemoryHighlights();

    QIcon getThemeIcon(const QString& resourcePath) const;
};

} // namespace PointerFinder2::UI

#pragma once

#include "../../Emulators/IEmulatorManager.h"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>

#include <cstdint>

namespace PointerFinder2::UI {

// Dialog allowing users to manually create first-class address entries
// for either standard pointer structures or static root array structures.
class NewAddressDialog : public QDialog {
    Q_OBJECT
  public:
    explicit NewAddressDialog(Emulators::IEmulatorManager* manager, uint32_t defaultAddress = 0, QWidget* parent = nullptr);
    ~NewAddressDialog() override;

    uint32_t getAddress() const;
    QString getInitialCodeNote() const;
    bool isArrayStructure() const;

  protected:
    void done(int r) override;

  private slots:
    void onStructureTypeChanged();
    void onCreateClicked();

  private:
    Emulators::IEmulatorManager* m_manager = nullptr;

    QLineEdit* m_addressEdit = nullptr;
    QRadioButton* m_typeArrayRadio = nullptr;
    QRadioButton* m_typePointerRadio = nullptr;
    QComboBox* m_rootTypeCombo = nullptr;
    QWidget* m_arrayParamsWidget = nullptr;
    QSpinBox* m_arrayBytesSpin = nullptr;
    QSpinBox* m_arrayStrideSpin = nullptr;
    QLineEdit* m_descEdit = nullptr;

    QLabel* m_previewLabel = nullptr;
    QPushButton* m_createBtn = nullptr;
    QPushButton* m_cancelBtn = nullptr;

    void setupLayout(uint32_t defaultAddress);
    void updatePreview();
    QString sanitizeHexInput(const QString& input) const;
    void loadPositionSettings();
    void savePositionSettings();
};

// Modal dialog for defining an inline array, pointer-to-array, upgrading an existing pointer,
// or creating a new root array structure from a Memory Viewer range selection.
class DefineArrayDialog : public QDialog {
  public:
    enum class Mode { InsertInScope, UpgradePointer, CreateRoot };

    DefineArrayDialog(Mode mode, const QString& contextLabel, int32_t defaultOffset, uint32_t startAddress, uint32_t selectedSpanBytes,
                      int defaultStride, const QString& defaultName, QWidget* parent = nullptr);
    ~DefineArrayDialog() override = default;

    int32_t getOffset() const { return m_parsedOffset; }
    uint32_t getRootAddress() const { return m_parsedRootAddr; }
    uint32_t getTotalBytes() const;
    uint32_t getStride() const;
    bool isPointerToArray() const;
    QString getArrayName() const;
    QString getDimensionTag() const;
    QString getFullDescription() const;

  protected:
    void done(int r) override;

  private:
    Mode m_mode = Mode::InsertInScope;
    uint32_t m_startAddress = 0;
    uint32_t m_selectedSpanBytes = 0;
    int32_t m_parsedOffset = 0;
    uint32_t m_parsedRootAddr = 0;

    QLineEdit* m_offsetEdit = nullptr;
    QSpinBox* m_totalBytesSpin = nullptr;
    QSpinBox* m_strideSpin = nullptr;
    QComboBox* m_kindCombo = nullptr;
    QLineEdit* m_nameEdit = nullptr;
    QLabel* m_previewLabel = nullptr;
    QLabel* m_remainderLabel = nullptr;

    void updatePreview();
    void loadPositionSettings();
    void savePositionSettings();
};

} // namespace PointerFinder2::UI

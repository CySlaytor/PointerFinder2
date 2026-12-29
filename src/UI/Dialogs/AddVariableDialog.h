#pragma once

#include <QComboBox>
#include <QDialog>
#include <QLineEdit>
#include <QPushButton>

namespace PointerFinder2::UI {

// Modal dialog providing separate data type selection and variable name entry
// when adding documented variables to a memory structure.
class AddVariableDialog : public QDialog {
    Q_OBJECT
  public:
    explicit AddVariableDialog(const QString& defaultType = "32-bit", const QString& defaultName = "Variable", QWidget* parent = nullptr);
    AddVariableDialog(const QString& defaultType, const QString& defaultName, const QString& scopeDisplay, int32_t defaultOffset,
                      bool isEditing, QWidget* parent = nullptr);
    ~AddVariableDialog() override = default;

    QString getDataType() const;
    QString getVariableName() const;
    QString getFullDescription() const;
    bool hasCustomOffset() const { return m_hasCustomOffset; }
    int32_t getOffset() const { return m_parsedOffset; }

  protected:
    void done(int r) override;

  private:
    QComboBox* m_typeCombo = nullptr;
    QLineEdit* m_nameEdit = nullptr;
    QLineEdit* m_offsetEdit = nullptr;
    QPushButton* m_okButton = nullptr;
    QPushButton* m_cancelButton = nullptr;
    QString m_scopeDisplay;
    int32_t m_parsedOffset = 0;
    bool m_isEditing = false;
    bool m_hasCustomOffset = false;

    void setupLayout(const QString& defaultType, const QString& defaultName);
    void loadPositionSettings();
    void savePositionSettings();
};

} // namespace PointerFinder2::UI

#pragma once

#include <QDialog>
#include <QLineEdit>
#include <QPushButton>

namespace PointerFinder2::UI {

// Compact modal dialog for naming newly added pointers without requiring manual format prefixes.
class AddPointerDialog : public QDialog {
    Q_OBJECT
  public:
    explicit AddPointerDialog(const QString& defaultName = "Pointer", QWidget* parent = nullptr);
    AddPointerDialog(const QString& defaultName, const QString& scopeDisplay, int32_t defaultOffset, bool isEditing,
                     QWidget* parent = nullptr);
    ~AddPointerDialog() override = default;

    QString getPointerName() const;
    QString getFullDescription(const QString& platformPointerType = "[32-bit] Pointer") const;
    bool hasCustomOffset() const { return m_hasCustomOffset; }
    int32_t getOffset() const { return m_parsedOffset; }

  protected:
    void done(int r) override;

  private:
    QLineEdit* m_nameEdit = nullptr;
    QLineEdit* m_offsetEdit = nullptr;
    QPushButton* m_okButton = nullptr;
    QPushButton* m_cancelButton = nullptr;
    QString m_scopeDisplay;
    int32_t m_parsedOffset = 0;
    bool m_isEditing = false;
    bool m_hasCustomOffset = false;

    void setupLayout(const QString& defaultName);
    void loadPositionSettings();
    void savePositionSettings();
};

} // namespace PointerFinder2::UI

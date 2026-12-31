#pragma once

#include <QCheckBox>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QWidget>

namespace PointerFinder2::UI {

// Encapsulates the Code Note Hierarchy Fixer panel (Panel 3)
// with its editor, style selector, indentation toggle, and clipboard actions.
class CodeNoteEditorWidget : public QWidget {
    Q_OBJECT
  public:
    explicit CodeNoteEditorWidget(QWidget* parent = nullptr);
    ~CodeNoteEditorWidget() override;

    QString toPlainText() const;
    void setPlainText(const QString& text);
    void clear();
    void setReadOnly(bool readOnly);
    void setStatusIndicators(int charCount, bool isUnsaved, bool isPreviewOnly);

    bool isUnicodeTree() const;
    void setUnicodeTree(bool enabled);

    // Retained for backward-compatible configuration mapping
    QString getStyle() const;
    void setStyle(const QString& style);

    bool isIndentDescriptions() const;
    void setIndentDescriptions(bool indent);

    int getCursorPosition() const;
    void setCursorPosition(int pos);

    void updateThemeIcons();

  signals:
    void fixHierarchyClicked();
    void hierarchyStyleChanged();
    void textEdited();
    void statusMessageRequested(const QString& message);

  private slots:
    void onCopyCodeNoteClicked();
    void onEditorContextMenuRequested(const QPoint& pos);

  private:
    QPlainTextEdit* m_codeNoteTextEdit = nullptr;
    QLabel* m_metaStatusLabel = nullptr;
    QCheckBox* m_unicodeTreeCheck = nullptr;
    QCheckBox* m_indentDescCheck = nullptr;
    QPushButton* m_fixHierarchyBtn = nullptr;
    QPushButton* m_copyCodeNoteBtn = nullptr;
    bool m_suppressTextChanged = false;

    void setupLayout();
    QIcon getThemeIcon(const QString& resourcePath) const;
};

} // namespace PointerFinder2::UI

#include "CodeNoteEditorWidget.h"

#include "Models/GlobalSettings.h"
#include "UI/Common/ThemeManager.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace PointerFinder2::UI {

using namespace PointerFinder2::DataModels;

CodeNoteEditorWidget::CodeNoteEditorWidget(QWidget* parent) : QWidget(parent) { setupLayout(); }

CodeNoteEditorWidget::~CodeNoteEditorWidget() = default;

QIcon CodeNoteEditorWidget::getThemeIcon(const QString& resourcePath) const {
    return ThemeManager::getIcon(resourcePath, GlobalSettings::activeTheme);
}

void CodeNoteEditorWidget::updateThemeIcons() {
    m_fixHierarchyBtn->setIcon(getThemeIcon(":/icons/hierarchy_fixer.svg"));
    m_copyCodeNoteBtn->setIcon(getThemeIcon(":/icons/copy.svg"));
}

void CodeNoteEditorWidget::setupLayout() {
    // --- Panel 3: Code Note Hierarchy Fixer ---
    auto* rightLayout = new QVBoxLayout(this);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(6);

    m_metaStatusLabel = new QLabel("Length: 0", this);
    m_metaStatusLabel->setObjectName("subTextDescLabel");
    rightLayout->addWidget(m_metaStatusLabel);

    m_codeNoteTextEdit = new QPlainTextEdit(this);
    QFont monoFont("Consolas", 9);
    monoFont.setStyleHint(QFont::Monospace);
    m_codeNoteTextEdit->setFont(monoFont);
    m_codeNoteTextEdit->setPlaceholderText(
        "Code Note displays here. You can paste raw pointer chains or edit lines directly, then click 'Fix Hierarchy' to merge...");
    m_codeNoteTextEdit->setContextMenuPolicy(Qt::CustomContextMenu);
    rightLayout->addWidget(m_codeNoteTextEdit, 1);

    // Hierarchy Controls Bar (positioned at bottom)
    auto* fixerBottomRow = new QHBoxLayout();

    m_unicodeTreeCheck = new QCheckBox("Unicode Tree", this);
    m_unicodeTreeCheck->setToolTip("Experimental feature: Use Unicode box-drawing characters (├─, └─, │) for tree hierarchy indentation "
                                   "instead of the configured prefix character.");
    m_unicodeTreeCheck->setFixedHeight(26);
    fixerBottomRow->addWidget(m_unicodeTreeCheck);

    m_indentDescCheck = new QCheckBox("Indent Descriptions", this);
    m_indentDescCheck->setToolTip("Indent attached value descriptions and enumerations (using dots) to match the parent pointer's level.");
    m_indentDescCheck->setChecked(true);
    m_indentDescCheck->setFixedHeight(26);
    fixerBottomRow->addWidget(m_indentDescCheck);

    m_fixHierarchyBtn = new QPushButton("Fix Hierarchy", this);
    m_fixHierarchyBtn->setIcon(getThemeIcon(":/icons/hierarchy_fixer.svg"));
    m_fixHierarchyBtn->setToolTip("Merge duplicate offsets, standardize delimiters, format pointer templates, and rebuild hierarchy.");
    m_fixHierarchyBtn->setFixedHeight(26);
    m_fixHierarchyBtn->setAutoDefault(false);
    m_fixHierarchyBtn->setDefault(false);
    fixerBottomRow->addWidget(m_fixHierarchyBtn);

    fixerBottomRow->addStretch();

    m_copyCodeNoteBtn = new QPushButton("Copy", this);
    m_copyCodeNoteBtn->setIcon(getThemeIcon(":/icons/copy.svg"));
    m_copyCodeNoteBtn->setFixedHeight(26);
    m_copyCodeNoteBtn->setAutoDefault(false);
    m_copyCodeNoteBtn->setDefault(false);
    fixerBottomRow->addWidget(m_copyCodeNoteBtn);

    rightLayout->addLayout(fixerBottomRow);

    connect(m_unicodeTreeCheck, &QCheckBox::checkStateChanged, this, &CodeNoteEditorWidget::hierarchyStyleChanged);
    connect(m_indentDescCheck, &QCheckBox::checkStateChanged, this, &CodeNoteEditorWidget::hierarchyStyleChanged);
    connect(m_fixHierarchyBtn, &QPushButton::clicked, this, &CodeNoteEditorWidget::fixHierarchyClicked);
    connect(m_copyCodeNoteBtn, &QPushButton::clicked, this, &CodeNoteEditorWidget::onCopyCodeNoteClicked);
    connect(m_codeNoteTextEdit, &QPlainTextEdit::textChanged, this, [this]() {
        if (!m_suppressTextChanged) {
            emit textEdited();
        }
    });
    connect(m_codeNoteTextEdit, &QWidget::customContextMenuRequested, this, &CodeNoteEditorWidget::onEditorContextMenuRequested);
}

QString CodeNoteEditorWidget::toPlainText() const { return m_codeNoteTextEdit ? m_codeNoteTextEdit->toPlainText() : QString(); }

void CodeNoteEditorWidget::setPlainText(const QString& text) {
    if (m_codeNoteTextEdit) {
        m_suppressTextChanged = true;
        m_codeNoteTextEdit->setPlainText(text);
        m_suppressTextChanged = false;
    }
}

void CodeNoteEditorWidget::clear() {
    if (m_codeNoteTextEdit) {
        m_suppressTextChanged = true;
        m_codeNoteTextEdit->clear();
        m_suppressTextChanged = false;
    }
}

void CodeNoteEditorWidget::setReadOnly(bool readOnly) {
    if (m_codeNoteTextEdit) {
        m_codeNoteTextEdit->setReadOnly(readOnly);
    }
}

void CodeNoteEditorWidget::setStatusIndicators(int charCount, bool isUnsaved, bool isPreviewOnly) {
    if (!m_metaStatusLabel)
        return;
    bool isDark = (GlobalSettings::activeTheme.compare("Light", Qt::CaseInsensitive) != 0);
    QString baseCol = isDark ? "#58B2FF" : "#1768C9";
    QString warnCol = isDark ? "#F2BE2C" : "#A57000";

    QString html = QString("<span style='color:%1;'>Length: %2</span>").arg(baseCol).arg(charCount);
    if (isUnsaved) {
        html += QString("&nbsp;&nbsp;<span style='color:%1;'>* Unsaved</span>").arg(warnCol);
    }
    if (isPreviewOnly) {
        html += QString("&nbsp;&nbsp;<span style='color:%1;'>(Preview Only)</span>").arg(warnCol);
    }
    m_metaStatusLabel->setText(html);
}

bool CodeNoteEditorWidget::isUnicodeTree() const { return m_unicodeTreeCheck ? m_unicodeTreeCheck->isChecked() : false; }

void CodeNoteEditorWidget::setUnicodeTree(bool enabled) {
    if (m_unicodeTreeCheck) {
        m_unicodeTreeCheck->blockSignals(true);
        m_unicodeTreeCheck->setChecked(enabled);
        m_unicodeTreeCheck->blockSignals(false);
    }
}

QString CodeNoteEditorWidget::getStyle() const { return isUnicodeTree() ? "Unicode Tree (├─)" : "Plusses (+)"; }

void CodeNoteEditorWidget::setStyle(const QString& style) { setUnicodeTree(style.startsWith("Unicode Tree", Qt::CaseInsensitive)); }

bool CodeNoteEditorWidget::isIndentDescriptions() const { return m_indentDescCheck ? m_indentDescCheck->isChecked() : true; }

void CodeNoteEditorWidget::setIndentDescriptions(bool indent) {
    if (m_indentDescCheck) {
        m_indentDescCheck->blockSignals(true);
        m_indentDescCheck->setChecked(indent);
        m_indentDescCheck->blockSignals(false);
    }
}

int CodeNoteEditorWidget::getCursorPosition() const { return m_codeNoteTextEdit ? m_codeNoteTextEdit->textCursor().position() : 0; }

void CodeNoteEditorWidget::setCursorPosition(int pos) {
    if (m_codeNoteTextEdit) {
        QTextCursor cur = m_codeNoteTextEdit->textCursor();
        cur.setPosition(std::min(pos, static_cast<int>(m_codeNoteTextEdit->toPlainText().length())));
        m_codeNoteTextEdit->setTextCursor(cur);
    }
}

void CodeNoteEditorWidget::onCopyCodeNoteClicked() {
    QString text = toPlainText();
    if (text.isEmpty())
        return;

    QApplication::clipboard()->setText(text);

    QString origText = m_copyCodeNoteBtn->text();
    m_copyCodeNoteBtn->setText("✓ Copied!");
    m_copyCodeNoteBtn->setEnabled(false);

    emit statusMessageRequested("Copied code note text to clipboard.");

    QTimer::singleShot(1500, this, [this, origText]() {
        m_copyCodeNoteBtn->setText(origText);
        m_copyCodeNoteBtn->setEnabled(true);
    });
}

void CodeNoteEditorWidget::onEditorContextMenuRequested(const QPoint& pos) {
    if (!m_codeNoteTextEdit)
        return;

    QMenu menu(this);
    const bool readOnly = m_codeNoteTextEdit->isReadOnly();
    const bool hasSelection = m_codeNoteTextEdit->textCursor().hasSelection();
    const bool hasText = !m_codeNoteTextEdit->document()->isEmpty();

    auto* undoAct = menu.addAction(getThemeIcon(":/icons/undo.svg"), "Undo", m_codeNoteTextEdit, &QPlainTextEdit::undo);
    undoAct->setShortcut(QKeySequence::Undo);
    undoAct->setEnabled(!readOnly && m_codeNoteTextEdit->document()->isUndoAvailable());

    auto* redoAct = menu.addAction(getThemeIcon(":/icons/redo.svg"), "Redo", m_codeNoteTextEdit, &QPlainTextEdit::redo);
    redoAct->setShortcut(QKeySequence::Redo);
    redoAct->setEnabled(!readOnly && m_codeNoteTextEdit->document()->isRedoAvailable());

    menu.addSeparator();

    auto* cutAct = menu.addAction(getThemeIcon(":/icons/cut.svg"), "Cut", m_codeNoteTextEdit, &QPlainTextEdit::cut);
    cutAct->setShortcut(QKeySequence::Cut);
    cutAct->setEnabled(!readOnly && hasSelection);

    auto* copyAct = menu.addAction(getThemeIcon(":/icons/copy.svg"), "Copy", m_codeNoteTextEdit, &QPlainTextEdit::copy);
    copyAct->setShortcut(QKeySequence::Copy);
    copyAct->setEnabled(hasSelection);

    auto* pasteAct = menu.addAction(getThemeIcon(":/icons/paste.svg"), "Paste", m_codeNoteTextEdit, &QPlainTextEdit::paste);
    pasteAct->setShortcut(QKeySequence::Paste);
    pasteAct->setEnabled(!readOnly && m_codeNoteTextEdit->canPaste());

    auto* deleteAct = menu.addAction(getThemeIcon(":/icons/delete.svg"), "Delete", this, [this]() {
        QTextCursor cursor = m_codeNoteTextEdit->textCursor();
        cursor.removeSelectedText();
        m_codeNoteTextEdit->setTextCursor(cursor);
    });
    deleteAct->setShortcut(QKeySequence::Delete);
    deleteAct->setEnabled(!readOnly && hasSelection);

    menu.addSeparator();

    auto* selectAllAct =
        menu.addAction(getThemeIcon(":/icons/select_all.svg"), "Select All", m_codeNoteTextEdit, &QPlainTextEdit::selectAll);
    selectAllAct->setShortcut(QKeySequence::SelectAll);
    selectAllAct->setEnabled(hasText);

    menu.exec(m_codeNoteTextEdit->viewport()->mapToGlobal(pos));
}

} // namespace PointerFinder2::UI

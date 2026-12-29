#include "EditValueDescriptionsDialog.h"

#include "Models/GlobalSettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QRegularExpression>
#include <QSettings>
#include <QShortcut>
#include <QVBoxLayout>

namespace PointerFinder2::UI {

EditValueDescriptionsDialog::EditValueDescriptionsDialog(const QString& variableName,
                                                         const QStringList& initialDescriptions,
                                                         QWidget* parent)
    : QDialog(parent), m_variableName(variableName) {
    setWindowTitle(QString("Value Descriptions - %1").arg(variableName.isEmpty() ? "Variable" : variableName));
    setModal(true);
    resize(480, 360);
    setMinimumSize(400, 260);
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

    setupLayout(initialDescriptions);
    loadPositionSettings();
}

void EditValueDescriptionsDialog::loadPositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    if (settings.contains("EditValueDescriptionsDialog")) {
        QString val = settings.value("EditValueDescriptionsDialog").toString();
        if (!val.startsWith("@ByteArray")) {
            QStringList parts = val.split(',');
            if (parts.size() >= 4) {
                bool okX = false, okY = false, okW = false, okH = false;
                int x = parts[0].trimmed().toInt(&okX);
                int y = parts[1].trimmed().toInt(&okY);
                int w = parts[2].trimmed().toInt(&okW);
                int h = parts[3].trimmed().toInt(&okH);
                if (okX && okY && okW && okH) {
                    move(x, y);
                    resize(std::max(w, 400), std::max(h, 260));
                }
            } else if (parts.size() >= 2) {
                bool okX = false, okY = false;
                int x = parts[0].trimmed().toInt(&okX);
                int y = parts[1].trimmed().toInt(&okY);
                if (okX && okY) {
                    move(x, y);
                }
            }
        }
    }
    settings.endGroup();
}

void EditValueDescriptionsDialog::savePositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    settings.setValue("EditValueDescriptionsDialog", QString("%1, %2, %3, %4").arg(pos().x()).arg(pos().y()).arg(width()).arg(height()));
    settings.endGroup();
}

void EditValueDescriptionsDialog::done(int r) {
    savePositionSettings();
    QDialog::done(r);
}

void EditValueDescriptionsDialog::setupLayout(const QStringList& initialDescriptions) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 12, 12, 12);
    mainLayout->setSpacing(8);

    auto* headerLabel = new QLabel(
        "<b>Value Descriptions:</b> (one per line, e.g. 0x01=Running)<br>"
        "<span style='color: #8B949E; font-size: 11px;'>Indentation dots are managed automatically. Paste your list freely.</span>",
        this);
    headerLabel->setWordWrap(true);
    mainLayout->addWidget(headerLabel);

    auto* toolsRow = new QHBoxLayout();
    toolsRow->setSpacing(6);
    auto* addBitsBtn = new QPushButton("+ Bit0..Bit7", this);
    addBitsBtn->setFixedHeight(22);
    addBitsBtn->setAutoDefault(false);
    addBitsBtn->setDefault(false);
    auto* clearAllBtn = new QPushButton("Clear All", this);
    clearAllBtn->setFixedHeight(22);
    clearAllBtn->setAutoDefault(false);
    clearAllBtn->setDefault(false);
    toolsRow->addWidget(addBitsBtn);
    toolsRow->addWidget(clearAllBtn);
    toolsRow->addStretch();
    mainLayout->addLayout(toolsRow);

    m_descriptionsTextEdit = new QPlainTextEdit(this);
    QFont monoFont("Consolas", 10);
    monoFont.setStyleHint(QFont::Monospace);
    m_descriptionsTextEdit->setFont(monoFont);
    m_descriptionsTextEdit->setPlaceholderText("0x00=Idle\n0x01=Walking\n0x02=Jumping");

    // Clean any leading dots from initial descriptions so the user edits pure value-description lines
    QStringList cleanLines;
    for (const auto& line : initialDescriptions) {
        QString trimmed = line.trimmed();
        int idx = 0;
        while (idx < trimmed.length() && (trimmed[idx] == '.' || trimmed[idx] == ' ')) {
            idx++;
        }
        cleanLines.append(trimmed.mid(idx).trimmed());
    }
    m_descriptionsTextEdit->setPlainText(cleanLines.join("\n"));
    mainLayout->addWidget(m_descriptionsTextEdit, 1);

    // Bottom Action Buttons with unconstrained custom styling to prevent theme clipping
    auto* btnLayout = new QHBoxLayout();
    btnLayout->setContentsMargins(0, 4, 0, 0);
    btnLayout->setSpacing(8);

    m_saveBtn = new QPushButton("Save", this);
    m_saveBtn->setObjectName("saveDescriptionsBtn");
    m_saveBtn->setMinimumWidth(80);
    m_saveBtn->setFixedHeight(24);
    m_saveBtn->setDefault(true);

    m_cancelBtn = new QPushButton("Cancel", this);
    m_cancelBtn->setObjectName("cancelDescriptionsBtn");
    m_cancelBtn->setMinimumWidth(75);
    m_cancelBtn->setFixedHeight(24);

    btnLayout->addStretch();
    btnLayout->addWidget(m_saveBtn);
    btnLayout->addWidget(m_cancelBtn);
    mainLayout->addLayout(btnLayout);

    connect(addBitsBtn, &QPushButton::clicked, this, [this]() {
        QString delim = DataModels::GlobalSettings::codeNoteSuffix;
        if (delim.isEmpty())
            delim = "=";
        QString cur = m_descriptionsTextEdit->toPlainText();
        for (int b = 0; b < 8; ++b) {
            if (!cur.isEmpty() && !cur.endsWith('\n'))
                cur += "\n";
            cur += QString("Bit%1%2Flag %1").arg(b).arg(delim);
        }
        m_descriptionsTextEdit->setPlainText(cur);
    });
    connect(clearAllBtn, &QPushButton::clicked, this, [this]() { m_descriptionsTextEdit->clear(); });

    auto* ctrlEnter = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    connect(ctrlEnter, &QShortcut::activated, this, &EditValueDescriptionsDialog::onSaveClicked);
    auto* ctrlEnterKp = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Enter), this);
    connect(ctrlEnterKp, &QShortcut::activated, this, &EditValueDescriptionsDialog::onSaveClicked);

    connect(m_saveBtn, &QPushButton::clicked, this, &EditValueDescriptionsDialog::onSaveClicked);
    connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    m_descriptionsTextEdit->setFocus();
}

void EditValueDescriptionsDialog::onSaveClicked() {
    accept();
}

QStringList EditValueDescriptionsDialog::getDescriptions() const {
    QString text = m_descriptionsTextEdit->toPlainText().trimmed();
    if (text.isEmpty())
        return {};

    QStringList rawLines = text.split(QRegularExpression("[\r\n]+"), Qt::SkipEmptyParts);
    QStringList result;
    for (const auto& line : rawLines) {
        QString trimmed = line.trimmed();
        int idx = 0;
        while (idx < trimmed.length() && (trimmed[idx] == '.' || trimmed[idx] == ' ')) {
            idx++;
        }
        QString clean = trimmed.mid(idx).trimmed();
        if (!clean.isEmpty()) {
            result.append(clean);
        }
    }
    return result;
}

} // namespace PointerFinder2::UI

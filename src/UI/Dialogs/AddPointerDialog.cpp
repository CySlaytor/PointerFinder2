#include "AddPointerDialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QVBoxLayout>

#include <cstdlib>

namespace PointerFinder2::UI {

AddPointerDialog::AddPointerDialog(const QString& defaultName, QWidget* parent)
    : AddPointerDialog(defaultName, "", 0, false, parent) {}

AddPointerDialog::AddPointerDialog(const QString& defaultName, const QString& scopeDisplay, int32_t defaultOffset, bool isEditing,
                                   QWidget* parent)
    : QDialog(parent), m_scopeDisplay(scopeDisplay), m_parsedOffset(defaultOffset), m_isEditing(isEditing) {
    setWindowTitle(isEditing ? "Edit Pointer" : "Add as Pointer");
    setModal(true);
    setFixedSize(390, scopeDisplay.isEmpty() ? 104 : 132);
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

    setupLayout(defaultName);
    loadPositionSettings();
}

void AddPointerDialog::loadPositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    if (settings.contains("AddPointerDialog")) {
        QString val = settings.value("AddPointerDialog").toString();
        if (!val.startsWith("@ByteArray")) {
            QStringList parts = val.split(',');
            if (parts.size() >= 2) {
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

void AddPointerDialog::savePositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    settings.setValue("AddPointerDialog", QString("%1, %2").arg(pos().x()).arg(pos().y()));
    settings.endGroup();
}

void AddPointerDialog::done(int r) {
    savePositionSettings();
    QDialog::done(r);
}

void AddPointerDialog::setupLayout(const QString& defaultName) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(10, 10, 10, 10);
    mainLayout->setSpacing(8);

    if (!m_scopeDisplay.isEmpty()) {
        auto* scopeRow = new QHBoxLayout();
        scopeRow->setSpacing(6);
        scopeRow->addWidget(new QLabel(QString("<b>Scope:</b> %1").arg(m_scopeDisplay), this));
        scopeRow->addStretch();

        QString hexOff = "0x" + QString("%1").arg(std::abs(m_parsedOffset), 2, 16, QChar('0')).toUpper();
        if (m_isEditing) {
            scopeRow->addWidget(new QLabel(QString("Offset: %1%2").arg(m_parsedOffset < 0 ? "-" : "", hexOff), this));
        } else {
            scopeRow->addWidget(new QLabel("Offset:", this));
            m_offsetEdit = new QLineEdit(hexOff, this);
            m_offsetEdit->setFont(QFont("Consolas", 9));
            m_offsetEdit->setFixedWidth(84);
            m_offsetEdit->setValidator(
                new QRegularExpressionValidator(QRegularExpression(R"(^[\+\-]?(?:0[xX])?[0-9a-fA-F]*$)"), m_offsetEdit));
            scopeRow->addWidget(m_offsetEdit);
        }
        mainLayout->addLayout(scopeRow);
    }

    auto* fieldLayout = new QVBoxLayout();
    fieldLayout->setSpacing(3);

    auto* label = new QLabel("Pointer Name:", this);
    m_nameEdit = new QLineEdit(this);
    m_nameEdit->setText(defaultName);
    m_nameEdit->setPlaceholderText("e.g. PlayerObject, Coordinates");

    fieldLayout->addWidget(label);
    fieldLayout->addWidget(m_nameEdit);
    mainLayout->addLayout(fieldLayout);

    auto* buttonLayout = new QHBoxLayout();
    m_okButton = new QPushButton("OK", this);
    m_okButton->setObjectName("okButton");
    m_okButton->setDefault(true);

    m_cancelButton = new QPushButton("Cancel", this);
    m_cancelButton->setObjectName("cancelButton");

    buttonLayout->addStretch();
    buttonLayout->addWidget(m_okButton);
    buttonLayout->addWidget(m_cancelButton);
    mainLayout->addLayout(buttonLayout);

    auto tryAccept = [this]() {
        if (m_offsetEdit) {
            QString clean = m_offsetEdit->text().trimmed();
            bool neg = clean.startsWith('-');
            if (clean.startsWith('-') || clean.startsWith('+'))
                clean = clean.mid(1);
            if (clean.startsWith("0x", Qt::CaseInsensitive))
                clean = clean.mid(2);
            bool ok = false;
            uint32_t absVal = clean.toUInt(&ok, 16);
            if (!ok) {
                QMessageBox::warning(this, "Invalid Offset", "Invalid offset format. Enter hexadecimal characters (0-9, A-F).");
                return;
            }
            m_parsedOffset = neg ? -static_cast<int32_t>(absVal) : static_cast<int32_t>(absVal);
            m_hasCustomOffset = true;
        }
        accept();
    };

    connect(m_okButton, &QPushButton::clicked, this, tryAccept);
    connect(m_cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_nameEdit, &QLineEdit::returnPressed, this, tryAccept);
    if (m_offsetEdit) {
        connect(m_offsetEdit, &QLineEdit::returnPressed, this, tryAccept);
    }

    m_nameEdit->setFocus();
    m_nameEdit->selectAll();
}

QString AddPointerDialog::getPointerName() const { return m_nameEdit ? m_nameEdit->text().trimmed() : QString(); }

QString AddPointerDialog::getFullDescription(const QString& platformPointerType) const {
    QString name = getPointerName();

    if (name.isEmpty() || name.compare("Pointer", Qt::CaseInsensitive) == 0) {
        return platformPointerType;
    }

    if (name.startsWith("[")) {
        return name;
    }

    if (name.startsWith("Pointer to ", Qt::CaseInsensitive)) {
        QString tag = platformPointerType;
        int bracketEnd = tag.indexOf(']');
        if (bracketEnd != -1) {
            tag = tag.left(bracketEnd + 1);
        } else {
            int spaceIdx = tag.indexOf(' ');
            if (spaceIdx != -1) {
                tag = tag.left(spaceIdx);
            }
        }
        return QString("%1 %2").arg(tag, name);
    }

    return QString("%1 to %2").arg(platformPointerType, name);
}

} // namespace PointerFinder2::UI

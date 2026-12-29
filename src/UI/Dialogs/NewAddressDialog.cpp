#include "NewAddressDialog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <cstdlib>

namespace PointerFinder2::UI {

NewAddressDialog::NewAddressDialog(Emulators::IEmulatorManager* manager, uint32_t defaultAddress, QWidget* parent)
    : QDialog(parent), m_manager(manager) {
    setWindowTitle("Create New Address / Structure");
    setModal(true);
    resize(440, 320);
    setMinimumSize(420, 280);
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

    setupLayout(defaultAddress);
    updatePreview();
    loadPositionSettings();
}

NewAddressDialog::~NewAddressDialog() = default;

void NewAddressDialog::loadPositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    if (settings.contains("NewAddressDialog")) {
        QString val = settings.value("NewAddressDialog").toString();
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

void NewAddressDialog::savePositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    settings.setValue("NewAddressDialog", QString("%1, %2").arg(pos().x()).arg(pos().y()));
    settings.endGroup();
}

void NewAddressDialog::done(int r) {
    savePositionSettings();
    QDialog::done(r);
}

void NewAddressDialog::setupLayout(uint32_t defaultAddress) {
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 12, 12, 12);
    mainLayout->setSpacing(10);

    // Address Form Row
    auto* addrForm = new QFormLayout();
    m_addressEdit = new QLineEdit(this);

    QString defaultAddrStr = "";
    if (defaultAddress != 0 && m_manager) {
        defaultAddrStr = m_manager->formatDisplayAddress(defaultAddress);
    } else if (defaultAddress != 0) {
        defaultAddrStr = QString::number(defaultAddress, 16).toUpper();
    }
    m_addressEdit->setText(defaultAddrStr);
    m_addressEdit->setPlaceholderText("e.g. 00492ED0");
    addrForm->addRow("Base Address (Hex):", m_addressEdit);
    mainLayout->addLayout(addrForm);

    // Structure Type Group
    auto* typeGroup = new QGroupBox("Structure Type", this);
    auto* typeLayout = new QVBoxLayout(typeGroup);

    m_rootTypeCombo = new QComboBox(typeGroup);
    m_rootTypeCombo->addItems({"Standard Structure / Pointer", "Array Structure ([NxM bytes])", "32-bit", "16-bit", "8-bit", "Float",
                               "32-bit BE", "16-bit BE", "Float BE"});
    typeLayout->addWidget(m_rootTypeCombo);

    m_arrayParamsWidget = new QWidget(typeGroup);
    auto* arrForm = new QFormLayout(m_arrayParamsWidget);
    arrForm->setContentsMargins(0, 4, 0, 0);
    m_arrayBytesSpin = new QSpinBox(m_arrayParamsWidget);
    m_arrayBytesSpin->setRange(1, 0x100000);
    m_arrayBytesSpin->setValue(64);
    m_arrayStrideSpin = new QSpinBox(m_arrayParamsWidget);
    m_arrayStrideSpin->setRange(0, 0x10000);
    m_arrayStrideSpin->setValue(16);
    arrForm->addRow("Total Bytes:", m_arrayBytesSpin);
    arrForm->addRow("Element Stride (0 = flat):", m_arrayStrideSpin);
    m_arrayParamsWidget->setVisible(false);
    typeLayout->addWidget(m_arrayParamsWidget);

    m_typeArrayRadio = new QRadioButton(typeGroup);
    m_typePointerRadio = new QRadioButton(typeGroup);
    m_typeArrayRadio->setVisible(false);
    m_typePointerRadio->setVisible(false);
    m_typePointerRadio->setChecked(true);

    mainLayout->addWidget(typeGroup);

    // Structure Name / Description Form
    auto* descForm = new QFormLayout();
    m_descEdit = new QLineEdit(this);
    m_descEdit->setText("New Structure");
    m_descEdit->setPlaceholderText("e.g. PlayerObject, GameState");
    descForm->addRow("Description:", m_descEdit);
    mainLayout->addLayout(descForm);

    // Live Generated Header Preview
    m_previewLabel = new QLabel(this);
    m_previewLabel->setObjectName("newAddressPreviewLabel");
    m_previewLabel->setWordWrap(true);
    mainLayout->addWidget(m_previewLabel);

    // Bottom Action Buttons
    auto* btnLayout = new QHBoxLayout();
    m_createBtn = new QPushButton("Create", this);
    m_createBtn->setObjectName("okButton");
    m_createBtn->setDefault(true);
    m_cancelBtn = new QPushButton("Cancel", this);
    m_cancelBtn->setObjectName("cancelButton");

    btnLayout->addStretch();
    btnLayout->addWidget(m_createBtn);
    btnLayout->addWidget(m_cancelBtn);
    mainLayout->addLayout(btnLayout);

    // Connections
    connect(m_rootTypeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { onStructureTypeChanged(); });
    connect(m_arrayBytesSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { updatePreview(); });
    connect(m_arrayStrideSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { updatePreview(); });
    connect(m_addressEdit, &QLineEdit::textChanged, this, [this]() { updatePreview(); });
    connect(m_descEdit, &QLineEdit::textChanged, this, [this]() { updatePreview(); });
    connect(m_addressEdit, &QLineEdit::returnPressed, this, &NewAddressDialog::onCreateClicked);
    connect(m_descEdit, &QLineEdit::returnPressed, this, &NewAddressDialog::onCreateClicked);

    connect(m_createBtn, &QPushButton::clicked, this, &NewAddressDialog::onCreateClicked);
    connect(m_cancelBtn, &QPushButton::clicked, this, &QDialog::reject);

    m_descEdit->setFocus();
    m_descEdit->selectAll();
}

void NewAddressDialog::onStructureTypeChanged() {
    int typeIdx = m_rootTypeCombo ? m_rootTypeCombo->currentIndex() : 0;
    bool isArr = (typeIdx == 1);
    m_typeArrayRadio->setChecked(isArr);
    m_typePointerRadio->setChecked(!isArr);
    if (m_arrayParamsWidget) {
        m_arrayParamsWidget->setVisible(isArr);
    }

    QString cur = m_descEdit->text().trimmed();
    if (isArr) {
        if (cur.isEmpty() || cur == "New Structure" || cur == "Pointer") {
            m_descEdit->setText("Array");
        }
        m_descEdit->setPlaceholderText("e.g. Array, Enemy array");
    } else if (typeIdx == 0) {
        if (cur.isEmpty() || cur == "Array") {
            m_descEdit->setText("New Structure");
        }
        m_descEdit->setPlaceholderText("e.g. PlayerObject, GameState");
    } else {
        m_descEdit->setPlaceholderText("e.g. Health, Score, Timer");
    }
    updatePreview();
}

void NewAddressDialog::updatePreview() {
    m_previewLabel->setText(QString("Generated Header: %1").arg(getInitialCodeNote()));
}

QString NewAddressDialog::sanitizeHexInput(const QString& input) const {
    QString clean = input.trimmed().toUpper();
    if (clean.startsWith("0X"))
        clean = clean.mid(2);

    QString result;
    for (QChar c : clean) {
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F')) {
            result.append(c);
        }
    }
    return result;
}

uint32_t NewAddressDialog::getAddress() const {
    QString clean = sanitizeHexInput(m_addressEdit->text());
    bool ok = false;
    uint32_t parsed = clean.toUInt(&ok, 16);
    return ok ? parsed : 0;
}

QString NewAddressDialog::getInitialCodeNote() const {
    QString desc = m_descEdit->text().trimmed();
    int typeIdx = m_rootTypeCombo ? m_rootTypeCombo->currentIndex() : 0;

    if (typeIdx == 1) {
        if (desc.isEmpty())
            desc = "Array";
        if (desc.startsWith("[")) {
            return desc;
        }
        int totalBytes = m_arrayBytesSpin ? m_arrayBytesSpin->value() : 64;
        int stride = m_arrayStrideSpin ? m_arrayStrideSpin->value() : 0;
        if (stride > 0 && totalBytes >= stride) {
            int count = totalBytes / stride;
            return QString("[%1x%2 bytes] %3").arg(count).arg(stride).arg(desc);
        }
        return QString("[%1 bytes] %2").arg(totalBytes).arg(desc);
    } else if (typeIdx >= 2) {
        QString tag = m_rootTypeCombo->currentText();
        return QString("[%1] %2").arg(tag, desc.isEmpty() ? "Variable" : desc);
    } else {
        if (desc.isEmpty())
            desc = "New Structure";
        uint32_t addr = getAddress();
        uint32_t dwordVal = 0;
        if (m_manager && m_manager->isAttached() && addr != 0) {
            auto valOpt = m_manager->readUInt32(addr);
            if (valOpt.has_value())
                dwordVal = valOpt.value();
        }
        QString ptrType = m_manager ? m_manager->getPlatformPointerTypeDescription(dwordVal) : "[32-bit] Pointer";
        if (desc.startsWith("[")) {
            return desc;
        }
        if (desc.compare("Pointer", Qt::CaseInsensitive) == 0) {
            return ptrType;
        }
        return QString("%1 to %2").arg(ptrType, desc);
    }
}

bool NewAddressDialog::isArrayStructure() const {
    return (m_rootTypeCombo ? m_rootTypeCombo->currentIndex() == 1 : m_typeArrayRadio->isChecked());
}

void NewAddressDialog::onCreateClicked() {
    QString clean = sanitizeHexInput(m_addressEdit->text());
    if (clean.isEmpty()) {
        QMessageBox::warning(this, "Input Required", "Please enter a valid hexadecimal memory address.");
        return;
    }

    bool ok = false;
    clean.toUInt(&ok, 16);
    if (!ok) {
        QMessageBox::warning(this, "Invalid Address", "The entered memory address is not valid hexadecimal.");
        return;
    }

    accept();
}

// =========================================================================================
// DefineArrayDialog
// =========================================================================================

DefineArrayDialog::DefineArrayDialog(Mode mode, const QString& contextLabel, int32_t defaultOffset, uint32_t startAddress,
                                     uint32_t selectedSpanBytes, int defaultStride, const QString& defaultName, QWidget* parent)
    : QDialog(parent), m_mode(mode), m_startAddress(startAddress), m_selectedSpanBytes(selectedSpanBytes), m_parsedOffset(defaultOffset),
      m_parsedRootAddr(startAddress) {
    if (m_mode == Mode::UpgradePointer) {
        setWindowTitle("Upgrade Pointer to Array");
    } else if (m_mode == Mode::CreateRoot) {
        setWindowTitle("Create Root Array Structure");
    } else {
        setWindowTitle("Define Array");
    }
    setModal(true);
    setFixedWidth(410);
    setWindowFlags(windowFlags() & ~Qt::WindowContextHelpButtonHint);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 10, 12, 10);
    mainLayout->setSpacing(8);
    mainLayout->setSizeConstraint(QLayout::SetFixedSize);

    // Context Header Row (matches AddVariableDialog / AddPointerDialog)
    auto* headerRow = new QHBoxLayout();
    headerRow->setSpacing(6);
    auto* ctxLabel = new QLabel(this);
    if (m_mode == Mode::UpgradePointer) {
        ctxLabel->setText(QString("<b>Target Pointer:</b> %1").arg(contextLabel));
    } else if (m_mode == Mode::CreateRoot) {
        ctxLabel->setText("<b>New Root Array</b>");
    } else {
        ctxLabel->setText(QString("<b>Scope:</b> %1").arg(contextLabel.isEmpty() ? "Root" : contextLabel));
    }
    headerRow->addWidget(ctxLabel);
    headerRow->addStretch();

    if (m_mode == Mode::UpgradePointer) {
        auto* offBadge =
            new QLabel(QString("Offset: +0x%1").arg(QString("%1").arg(std::abs(defaultOffset), 2, 16, QChar('0')).toUpper()), this);
        offBadge->setObjectName("subTextDescLabel");
        headerRow->addWidget(offBadge);
    } else if (m_mode == Mode::InsertInScope || m_mode == Mode::CreateRoot) {
        headerRow->addWidget(new QLabel(m_mode == Mode::CreateRoot ? "Base:" : "Offset:", this));
        m_offsetEdit = new QLineEdit(this);
        m_offsetEdit->setFont(QFont("Consolas", 9));
        m_offsetEdit->setValidator(new QRegularExpressionValidator(QRegularExpression(R"(^(?:0[xX])?[0-9a-fA-F]*$)"), m_offsetEdit));
        if (m_mode == Mode::CreateRoot) {
            m_offsetEdit->setFixedWidth(96);
            m_offsetEdit->setText("0x" + QString("%1").arg(startAddress, 8, 16, QChar('0')).toUpper());
        } else {
            m_offsetEdit->setFixedWidth(74);
            m_offsetEdit->setText("0x" + QString("%1").arg(std::abs(defaultOffset), 2, 16, QChar('0')).toUpper());
        }
        headerRow->addWidget(m_offsetEdit);
    }
    mainLayout->addLayout(headerRow);

    if (m_selectedSpanBytes > 0) {
        auto* selLbl = new QLabel(QString("Selected Range: 0x%1 - 0x%2  (%3 bytes / 0x%4)")
                                      .arg(QString("%1").arg(m_startAddress, 8, 16, QChar('0')).toUpper())
                                      .arg(QString("%1").arg(m_startAddress + m_selectedSpanBytes - 1, 8, 16, QChar('0')).toUpper())
                                      .arg(m_selectedSpanBytes)
                                      .arg(QString::number(m_selectedSpanBytes, 16).toUpper()),
                                  this);
        selLbl->setObjectName("subTextDescLabel");
        mainLayout->addWidget(selLbl);
    }

    // Side-by-side Total Bytes & Element Size columns
    auto* dimsRow = new QHBoxLayout();
    dimsRow->setSpacing(10);

    auto* totalCol = new QVBoxLayout();
    totalCol->setSpacing(3);
    totalCol->addWidget(new QLabel("Total Bytes:", this));
    m_totalBytesSpin = new QSpinBox(this);
    m_totalBytesSpin->setRange(1, 0x100000);
    m_totalBytesSpin->setValue(static_cast<int>(std::max(1U, selectedSpanBytes)));
    m_totalBytesSpin->setFixedHeight(24);
    totalCol->addWidget(m_totalBytesSpin);
    dimsRow->addLayout(totalCol, 1);

    auto* strideCol = new QVBoxLayout();
    strideCol->setSpacing(3);
    strideCol->addWidget(new QLabel("Element Size (0 = flat):", this));
    m_strideSpin = new QSpinBox(this);
    m_strideSpin->setRange(0, 0x10000);
    m_strideSpin->setValue(std::max(0, defaultStride));
    m_strideSpin->setFixedHeight(24);
    strideCol->addWidget(m_strideSpin);
    dimsRow->addLayout(strideCol, 1);

    mainLayout->addLayout(dimsRow);

    // Compact Stride Preset Row
    auto* presetRow = new QHBoxLayout();
    presetRow->setSpacing(4);
    auto* presetLbl = new QLabel("Presets:", this);
    presetLbl->setObjectName("subTextDescLabel");
    presetRow->addWidget(presetLbl);
    auto addPreset = [&](const QString& text, int val) {
        auto* btn = new QPushButton(text, this);
        btn->setFixedHeight(22);
        btn->setMinimumWidth(44);
        btn->setAutoDefault(false);
        btn->setDefault(false);
        connect(btn, &QPushButton::clicked, this, [this, val]() { m_strideSpin->setValue(val); });
        presetRow->addWidget(btn);
    };
    addPreset("Flat", 0);
    addPreset("4 B", 4);
    addPreset("8 B", 8);
    addPreset("16 B", 16);
    addPreset("32 B", 32);
    presetRow->addStretch();
    mainLayout->addLayout(presetRow);

    // Name (and optional Array Kind)
    auto* nameCol = new QVBoxLayout();
    nameCol->setSpacing(3);
    nameCol->addWidget(new QLabel("Array Name:", this));
    m_nameEdit = new QLineEdit(this);
    m_nameEdit->setText(defaultName.isEmpty() ? "Array" : defaultName);
    m_nameEdit->setFixedHeight(24);
    nameCol->addWidget(m_nameEdit);
    mainLayout->addLayout(nameCol);

    if (m_mode == Mode::InsertInScope) {
        auto* kindCol = new QVBoxLayout();
        kindCol->setSpacing(3);
        kindCol->addWidget(new QLabel("Array Kind:", this));
        m_kindCombo = new QComboBox(this);
        m_kindCombo->addItems({"Inline Array ([NxM bytes] Name)", "Pointer to Array ([NxM bytes] Pointer to Name)"});
        m_kindCombo->setFixedHeight(24);
        kindCol->addWidget(m_kindCombo);
        mainLayout->addLayout(kindCol);
    }

    // Live Preview & Remainder Note
    auto* previewBox = new QVBoxLayout();
    previewBox->setSpacing(2);
    m_previewLabel = new QLabel(this);
    m_previewLabel->setObjectName("newAddressPreviewLabel");
    m_previewLabel->setWordWrap(true);
    previewBox->addWidget(m_previewLabel);

    m_remainderLabel = new QLabel(this);
    m_remainderLabel->setWordWrap(true);
    m_remainderLabel->setStyleSheet("color: #d97706; font-size: 11px;");
    previewBox->addWidget(m_remainderLabel);
    mainLayout->addLayout(previewBox);

    // Bottom Action Buttons
    auto* btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 2, 0, 0);
    btnRow->setSpacing(6);
    auto* okBtn = new QPushButton("Define", this);
    okBtn->setObjectName("okButton");
    okBtn->setFixedHeight(26);
    okBtn->setMinimumWidth(75);
    okBtn->setDefault(true);
    auto* cancelBtn = new QPushButton("Cancel", this);
    cancelBtn->setObjectName("cancelButton");
    cancelBtn->setFixedHeight(26);
    cancelBtn->setMinimumWidth(75);
    btnRow->addStretch();
    btnRow->addWidget(okBtn);
    btnRow->addWidget(cancelBtn);
    mainLayout->addLayout(btnRow);

    connect(m_totalBytesSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { updatePreview(); });
    connect(m_strideSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int) { updatePreview(); });
    if (m_kindCombo) {
        connect(m_kindCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { updatePreview(); });
    }
    connect(m_nameEdit, &QLineEdit::textChanged, this, [this](const QString&) { updatePreview(); });

    auto tryAccept = [this]() {
        if (m_offsetEdit) {
            QString clean = m_offsetEdit->text().trimmed();
            if (clean.startsWith("0x", Qt::CaseInsensitive))
                clean = clean.mid(2);
            bool ok = false;
            uint32_t parsed = clean.toUInt(&ok, 16);
            if (!ok || (m_mode == Mode::CreateRoot && parsed == 0)) {
                QMessageBox::warning(this, "Invalid Hex Input", "Please enter a valid hexadecimal offset or address.");
                return;
            }
            if (m_mode == Mode::CreateRoot) {
                m_parsedRootAddr = parsed;
            } else {
                m_parsedOffset = static_cast<int32_t>(parsed);
            }
        }
        accept();
    };

    connect(okBtn, &QPushButton::clicked, this, tryAccept);
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_nameEdit, &QLineEdit::returnPressed, this, tryAccept);
    if (m_offsetEdit) {
        connect(m_offsetEdit, &QLineEdit::returnPressed, this, tryAccept);
    }

    updatePreview();
    loadPositionSettings();
    m_nameEdit->setFocus();
    m_nameEdit->selectAll();
}

void DefineArrayDialog::loadPositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    if (settings.contains("DefineArrayDialog")) {
        QString val = settings.value("DefineArrayDialog").toString();
        if (!val.startsWith("@ByteArray")) {
            QStringList parts = val.split(',');
            if (parts.size() >= 2) {
                bool okX = false, okY = false;
                int x = parts[0].trimmed().toInt(&okX);
                int y = parts[1].trimmed().toInt(&okY);
                if (okX && okY)
                    move(x, y);
            }
        }
    }
    settings.endGroup();
}

void DefineArrayDialog::savePositionSettings() {
    QString iniPath = QDir(QCoreApplication::applicationDirPath()).filePath("settings.ini");
    QSettings settings(iniPath, QSettings::IniFormat);
    settings.beginGroup("DialogPositions");
    settings.setValue("DefineArrayDialog", QString("%1, %2").arg(pos().x()).arg(pos().y()));
    settings.endGroup();
}

void DefineArrayDialog::done(int r) {
    savePositionSettings();
    QDialog::done(r);
}

uint32_t DefineArrayDialog::getTotalBytes() const { return static_cast<uint32_t>(m_totalBytesSpin ? m_totalBytesSpin->value() : 1); }

uint32_t DefineArrayDialog::getStride() const { return static_cast<uint32_t>(m_strideSpin ? m_strideSpin->value() : 0); }

bool DefineArrayDialog::isPointerToArray() const {
    if (m_mode == Mode::UpgradePointer)
        return true;
    if (m_mode == Mode::CreateRoot)
        return false;
    return m_kindCombo && m_kindCombo->currentIndex() == 1;
}

QString DefineArrayDialog::getArrayName() const {
    QString base = m_nameEdit ? m_nameEdit->text().trimmed() : "";
    return base.isEmpty() ? "Array" : base;
}

QString DefineArrayDialog::getDimensionTag() const {
    uint32_t total = getTotalBytes();
    uint32_t stride = getStride();
    if (stride > 0 && total >= stride) {
        return QString("%1x%2 bytes").arg(total / stride).arg(stride);
    }
    return QString("%1 bytes").arg(total);
}

QString DefineArrayDialog::getFullDescription() const {
    QString base = getArrayName();
    QString finalName = (isPointerToArray() && !base.startsWith("Pointer", Qt::CaseInsensitive)) ? ("Pointer to " + base) : base;
    return QString("[%1] %2").arg(getDimensionTag(), finalName);
}

void DefineArrayDialog::updatePreview() {
    uint32_t total = getTotalBytes();
    uint32_t stride = getStride();
    if (stride > 0 && total >= stride) {
        uint32_t count = total / stride;
        uint32_t rem = total % stride;
        m_previewLabel->setText(QString("Preview: %1").arg(getFullDescription()));
        if (rem > 0) {
            m_remainderLabel->setText(
                QString("Note: %1 B is not a multiple of %2 B (%3 remainder B omitted).").arg(total).arg(stride).arg(rem));
            m_remainderLabel->setVisible(true);
        } else {
            m_remainderLabel->setVisible(false);
        }
    } else {
        m_previewLabel->setText(QString("Preview: %1").arg(getFullDescription()));
        m_remainderLabel->setVisible(false);
    }
}

} // namespace PointerFinder2::UI

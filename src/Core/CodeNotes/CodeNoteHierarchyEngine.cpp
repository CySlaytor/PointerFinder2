#include "CodeNoteHierarchyEngine.h"

#include "../../Models/GlobalSettings.h"
#include "CodeNoteHelper.h"

#include <QRegularExpression>

#include <algorithm>
#include <map>

namespace PointerFinder2::Core {

std::vector<std::shared_ptr<CodeNoteNode>> CodeNoteHierarchyEngine::parseLinesToTree(const QStringList& lines, QString& outHeaderComment) {
    auto rootNodes = std::make_shared<std::vector<std::shared_ptr<CodeNoteNode>>>();

    struct StackFrame {
        int indent;
        std::vector<std::shared_ptr<CodeNoteNode>>* parentList;
    };

    std::vector<StackFrame> stack;
    stack.push_back({-1, rootNodes.get()});
    std::shared_ptr<CodeNoteNode> lastNode = nullptr;
    int lineIndex = 0;
    bool hasEncounteredOffset = false;

    // Support standard offset jumps (+0x, -0x) as well as array element offsets (|0x, |+0x, |-0x)
    QRegularExpression offsetSearch("(?:\\|[\\+\\-]?|[\\+\\-])0x[0-9a-fA-F]+", QRegularExpression::CaseInsensitiveOption);

    for (const auto& line : lines) {
        QString trimmedLine = line.trimmed();
        if (trimmedLine.isEmpty()) {
            if (!hasEncounteredOffset) {
                if (!outHeaderComment.isEmpty())
                    outHeaderComment.append("\n");
            }
            lineIndex++;
            continue;
        }

        int indent = 0;
        QString content;
        QString untrimmedLine = line;

        auto offsetMatch = offsetSearch.match(untrimmedLine);
        bool isOffsetLine = offsetMatch.hasMatch();

        if (isOffsetLine) {
            hasEncounteredOffset = true;
            int offsetPos = offsetMatch.capturedStart();
            QString prefix = untrimmedLine.left(offsetPos);

            bool hasBoxChar = false;
            for (QChar c : prefix) {
                if (c == L'│' || c == ' ' || c == L'├' || c == L'└' || c == L'┬' || c == L'─') {
                    hasBoxChar = true;
                    break;
                }
            }

            if (hasBoxChar) {
                indent = (prefix.length() > 0) ? (prefix.length() - 1) : 0;
            } else {
                indent = prefix.length();
            }

            content = untrimmedLine.mid(offsetPos).trimmed();

            // If content starts with an array-dereference compound (e.g., "|+0x..."),
            // it naturally represents a child level beneath the array element (|0x...).
            if (content.startsWith("|+") || content.startsWith("|-")) {
                indent += 1;
            }
        } else {
            indent = 0;
            content = trimmedLine;
        }

        if (indent < 0)
            indent = 0;

        if (!hasEncounteredOffset && !isOffsetLine) {
            if (!outHeaderComment.isEmpty())
                outHeaderComment.append("\n");
            outHeaderComment.append(trimmedLine);
            lineIndex++;
            continue;
        }

        bool isAttachedNote = !isOffsetLine && (lastNode != nullptr);

        if (isAttachedNote) {
            // Strip all leading prefix dots, pipes, or spaces for clean data representation
            QString cleanNote = trimmedLine;
            int prefixChars = 0;
            while (prefixChars < cleanNote.length() &&
                   (cleanNote[prefixChars] == '.' || cleanNote[prefixChars] == ' ' || cleanNote[prefixChars] == L'│')) {
                prefixChars++;
            }
            cleanNote = cleanNote.mid(prefixChars).trimmed();

            // Strip accidental leading delimiter left from previous mangled fixes
            if (cleanNote.startsWith('=') && cleanNote.length() > 1 && cleanNote[1] != '=') {
                cleanNote = cleanNote.mid(1).trimmed();
            }

            if (!cleanNote.isEmpty()) {
                auto noteNode = std::make_shared<CodeNoteNode>();
                noteNode->content = cleanNote;
                noteNode->originalIndex = lineIndex;
                lastNode->children.push_back(noteNode);
            }
        } else {
            while (stack.back().indent >= indent) {
                stack.pop_back();
            }

            auto node = std::make_shared<CodeNoteNode>();
            node->content = content;
            node->originalIndex = lineIndex;

            stack.back().parentList->push_back(node);
            stack.push_back({indent, &(node->children)});
            lastNode = node;
        }
        lineIndex++;
    }
    return *rootNodes;
}

std::vector<std::shared_ptr<CodeNoteNode>> CodeNoteHierarchyEngine::mergeTree(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes) {
    std::vector<std::shared_ptr<CodeNoteNode>> finalNodes;
    std::map<QString, std::vector<std::shared_ptr<CodeNoteNode>>> mergeableGroups;
    std::vector<std::shared_ptr<CodeNoteNode>> nonMergeableNodes;

    QRegularExpression offsetRegex("^((?:\\|[\\+\\-]?|[\\+\\-])0x[0-9a-fA-F]+)", QRegularExpression::CaseInsensitiveOption);

    for (const auto& node : nodes) {
        auto match = offsetRegex.match(node->content);
        if (match.hasMatch()) {
            QString rawKey = match.captured(1);
            QString pipePrefix = rawKey.startsWith('|') ? "|" : "";
            QString offsetPart = rawKey.startsWith('|') ? rawKey.mid(1) : rawKey;
            QString sign = offsetPart.startsWith('-') ? "-" : (offsetPart.startsWith('+') ? "+" : "");
            QString hexPart = offsetPart.startsWith('-') || offsetPart.startsWith('+') ? offsetPart.mid(1) : offsetPart;
            if (hexPart.startsWith("0x", Qt::CaseInsensitive)) {
                hexPart = hexPart.mid(2);
            }
            bool ok;
            qlonglong offsetVal = hexPart.toLongLong(&ok, 16);
            QString key = QString("%1%20x%3").arg(pipePrefix).arg(sign).arg(QString("%1").arg(offsetVal, 2, 16, QChar('0')).toLower());

            mergeableGroups[key].push_back(node);
        } else {
            nonMergeableNodes.push_back(node);
        }
    }

    QRegularExpression contentRegex("^((?:\\|[\\+\\-]?|[\\+\\-])0x)([0-9a-fA-F]+)(.*)", QRegularExpression::CaseInsensitiveOption);

    for (const auto& [key, group] : mergeableGroups) {
        auto representative = group.front();
        for (const auto& n : group) {
            if (n->originalIndex < representative->originalIndex) {
                representative = n;
            }
        }

        QString bestContent = representative->content;
        for (const auto& n : group) {
            if (n->content.length() > bestContent.length()) {
                bestContent = n->content;
            }
        }

        auto contentMatch = contentRegex.match(bestContent);
        if (contentMatch.hasMatch()) {
            QString signAndPrefix = contentMatch.captured(1);
            qlonglong offsetVal = contentMatch.captured(2).toLongLong(nullptr, 16);
            QString restOfLine = contentMatch.captured(3);
            bestContent = QString("%1%2%3")
                              .arg(signAndPrefix.toLower())
                              .arg(QString("%1").arg(offsetVal, 2, 16, QChar('0')).toLower())
                              .arg(restOfLine);
        }

        auto newNode = std::make_shared<CodeNoteNode>();
        newNode->content = bestContent;
        newNode->originalIndex = representative->originalIndex;

        std::vector<std::shared_ptr<CodeNoteNode>> allChildren;
        for (const auto& n : group) {
            allChildren.insert(allChildren.end(), n->children.begin(), n->children.end());
        }

        if (!allChildren.empty()) {
            newNode->children = mergeTree(allChildren);
        }
        finalNodes.push_back(newNode);
    }

    for (auto node : nonMergeableNodes) {
        if (!node->children.empty()) {
            node->children = mergeTree(node->children);
        }
        finalNodes.push_back(node);
    }

    return sortNodes(finalNodes);
}

std::vector<std::shared_ptr<CodeNoteNode>> CodeNoteHierarchyEngine::sortNodes(std::vector<std::shared_ptr<CodeNoteNode>>& nodes) {
    static const QRegularExpression offsetRegex("^(?:\\|([\\+\\-]?)|([\\+\\-]))0x([0-9a-fA-F]+)",
                                                QRegularExpression::CaseInsensitiveOption);

    auto parseSigned = [&](const QString& text, bool& outIsOffset) -> int32_t {
        auto m = offsetRegex.match(text);
        if (!m.hasMatch()) {
            outIsOffset = false;
            return 0;
        }
        outIsOffset = true;
        QString sign = !m.captured(1).isEmpty() ? m.captured(1) : m.captured(2);
        bool ok = false;
        uint32_t absVal = m.captured(3).toUInt(&ok, 16);
        int32_t signedVal = ok ? static_cast<int32_t>(absVal) : 0;
        return (sign == "-") ? -signedVal : signedVal;
    };

    std::sort(nodes.begin(), nodes.end(), [&](const std::shared_ptr<CodeNoteNode>& a, const std::shared_ptr<CodeNoteNode>& b) {
        bool aIsOffset = false;
        bool bIsOffset = false;
        int32_t aVal = parseSigned(a->content, aIsOffset);
        int32_t bVal = parseSigned(b->content, bIsOffset);

        if (aIsOffset != bIsOffset) {
            return !aIsOffset;
        }

        if (aIsOffset && aVal != bVal) {
            return aVal < bVal;
        }

        return a->originalIndex < b->originalIndex;
    });

    return nodes;
}

QString CodeNoteHierarchyEngine::rebuildTextFromTree(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes, int indentLevel,
                                                     bool useUnicodeTree, bool indentDescriptions, const QString& headerComment,
                                                     std::vector<bool> ancestorIsLast, int parentNestingLevel,
                                                     const QString& delimiterSuffix, bool autoPopulateTemplate,
                                                     const QString& pointerTypeTemplate, const QString& indentPrefix,
                                                     const std::vector<int>& ancestorPipeLevels) {
    QString sb = "";

    // Resolve active delimiter: prefer explicit parameter, fall back to global setting, then "="
    QString effectiveDelimiter = !delimiterSuffix.isEmpty() ? delimiterSuffix : DataModels::GlobalSettings::codeNoteSuffix;
    if (effectiveDelimiter.isEmpty())
        effectiveDelimiter = "=";

    if (indentLevel == 0 && !headerComment.trimmed().isEmpty()) {
        // Rebuild top-level header and standardize any root-level enumeration lines
        QStringList headerLines = headerComment.split('\n');
        QStringList formattedHeader;

        static const QRegularExpression rootEnumKvRegex(R"(^((?:0x[0-9a-fA-F]+|\d+|Bit\s*\d+))\s*([=:]|\s-\s)\s*(.*)$)",
                                                        QRegularExpression::CaseInsensitiveOption);

        for (int i = 0; i < headerLines.size(); ++i) {
            QString hLine = headerLines[i].trimmed();
            if (i > 0) {
                auto match = rootEnumKvRegex.match(hLine);
                if (match.hasMatch()) {
                    QString key = match.captured(1).trimmed();
                    QString val = match.captured(3).trimmed();
                    formattedHeader.append(key + effectiveDelimiter + val);
                    continue;
                }
            }
            formattedHeader.append(hLine);
        }

        sb.append(formattedHeader.join("\n").trimmed() + "\n\n");
    }

    static const QRegularExpression offsetRegex("^((?:\\|[\\+\\-]?|[\\+\\-])0x[0-9a-fA-F]+)(?:\\s*([=:|]|\\s-\\s)\\s*|\\s+)(.*)$",
                                                QRegularExpression::CaseInsensitiveOption);

    // Matches distinct key-value declarations (e.g. "Bit0=...", "0x00=...", "1=...")
    static const QRegularExpression attachedEnumKvRegex(R"(^((?:0x[0-9a-fA-F]+|\d+|Bit\s*\d+))\s*([=:]|\s-\s)\s*(.*)$)",
                                                        QRegularExpression::CaseInsensitiveOption);

    // Matches named key-value declarations strictly with '=' or ':' (e.g. "Key=Value"), avoiding false splits on hyphens
    static const QRegularExpression attachedNamedKvRegex(R"(^([A-Za-z0-9_]+)\s*([=:])\s*(.*)$)",
                                                         QRegularExpression::CaseInsensitiveOption);

    for (size_t i = 0; i < nodes.size(); ++i) {
        const auto& node = nodes[i];
        bool isLastChild = (i == nodes.size() - 1);

        bool isPointerOffset =
            node->content.startsWith("+0x", Qt::CaseInsensitive) || node->content.startsWith("-0x", Qt::CaseInsensitive) ||
            node->content.startsWith("|0x", Qt::CaseInsensitive) || node->content.startsWith("|+0x", Qt::CaseInsensitive) ||
            node->content.startsWith("|-0x", Qt::CaseInsensitive);
        bool isAttachedNote = !isPointerOffset;

        bool hasPointerChildren = false;
        for (const auto& child : node->children) {
            if (child->content.startsWith("+0x", Qt::CaseInsensitive) || child->content.startsWith("-0x", Qt::CaseInsensitive) ||
                child->content.startsWith("|0x", Qt::CaseInsensitive) || child->content.startsWith("|+0x", Qt::CaseInsensitive) ||
                child->content.startsWith("|-0x", Qt::CaseInsensitive)) {
                hasPointerChildren = true;
                break;
            }
        }

        QString prefix = "";
        int nextNestingLevel = 0;
        std::vector<int> childPipeLevels = ancestorPipeLevels;

        if (useUnicodeTree) {
            if (isAttachedNote) {
                if (indentDescriptions && indentLevel > 1) {
                    for (int a = 0; a < indentLevel - 2; ++a) {
                        prefix.append(ancestorIsLast[a] ? " " : "│");
                    }
                    prefix.append(ancestorIsLast[indentLevel - 2] ? "  " : "│ ");
                }
            } else {
                if (indentLevel > 0) {
                    for (int a = 0; a < indentLevel - 1; ++a) {
                        prefix.append(ancestorIsLast[a] ? " " : "│");
                    }
                    prefix.append(isLastChild ? "└" : "├");
                    prefix.append(hasPointerChildren ? "┬" : "─");
                }
            }
            nextNestingLevel = indentLevel + 1;
        } else {
            QChar indentChar = '+';
            if (!indentPrefix.isEmpty()) {
                indentChar = indentPrefix.at(0);
            } else if (!DataModels::GlobalSettings::codeNotePrefix.isEmpty()) {
                indentChar = DataModels::GlobalSettings::codeNotePrefix.at(0);
            }

            if (isAttachedNote) {
                if (indentDescriptions) {
                    // Dynamically match the parent pointer's nesting level so descriptions align directly underneath
                    int dotCount = (parentNestingLevel > 0) ? parentNestingLevel : std::max(1, indentLevel);
                    prefix = QString(dotCount, '.');
                    nextNestingLevel = dotCount + 1;
                }
            } else {
                auto buildPipeAwarePrefix = [&](int totalCols) -> QString {
                    if (totalCols <= 0)
                        return "";
                    QString p(totalCols, indentChar);
                    for (int pipeCol : ancestorPipeLevels) {
                        if (pipeCol >= 0 && pipeCol < totalCols) {
                            p[pipeCol] = '|';
                        }
                    }
                    return p;
                };

                // Array element offsets (|0x..) align directly at root without plusses, or to child depth.
                // Preserve all ancestor pipe columns so nested arrays inside arrays keep every '|' intact.
                if (node->content.startsWith('|')) {
                    int pipeCol = (node->content.startsWith("|+") || node->content.startsWith("|-"))
                                      ? ((indentLevel > 1) ? (indentLevel - 1) : 0)
                                      : ((indentLevel > 0) ? indentLevel : 0);
                    prefix = buildPipeAwarePrefix(pipeCol);
                    if (std::find(childPipeLevels.begin(), childPipeLevels.end(), pipeCol) == childPipeLevels.end()) {
                        childPipeLevels.push_back(pipeCol);
                    }
                } else {
                    prefix = buildPipeAwarePrefix(indentLevel);
                }

                // Dynamically calculate the exact character width before the hexadecimal offset starts
                QString fullLine = prefix + node->content;
                int oxIndex = fullLine.indexOf("0x", 0, Qt::CaseInsensitive);
                if (oxIndex > 0) {
                    nextNestingLevel = oxIndex;
                } else {
                    nextNestingLevel = prefix.length() + 1;
                }
            }
        }

        // Normalize line delimiters and format pointer templates
        QString normalizedContent = node->content;

        if (isPointerOffset) {
            auto match = offsetRegex.match(node->content);
            if (match.hasMatch()) {
                QString offsetToken = match.captured(1);
                QString desc = match.captured(3).trimmed();

                // Auto-populate intermediate pointer templates if requested
                if (hasPointerChildren && autoPopulateTemplate) {
                    desc = CodeNoteHelper::formatPointerDescription(desc, pointerTypeTemplate);
                }

                if (!desc.isEmpty()) {
                    normalizedContent = offsetToken + effectiveDelimiter + desc;
                } else {
                    normalizedContent = offsetToken;
                }
            }
        } else if (isAttachedNote) {
            // Normalize key-value delimiters on attached notes (e.g. "Bit0 = Name" -> "Bit0=Name")
            auto enumMatch = attachedEnumKvRegex.match(node->content);
            auto namedMatch = attachedNamedKvRegex.match(node->content);

            if (enumMatch.hasMatch()) {
                QString key = enumMatch.captured(1).trimmed();
                QString val = enumMatch.captured(3).trimmed();
                normalizedContent = key + effectiveDelimiter + val;
            } else if (namedMatch.hasMatch()) {
                QString key = namedMatch.captured(1).trimmed();
                QString val = namedMatch.captured(3).trimmed();
                normalizedContent = key + effectiveDelimiter + val;
            } else {
                // Preserve description content without prepending a stray delimiter
                normalizedContent = node->content.trimmed();
            }
        }

        sb.append(QString("%1%2\n").arg(prefix).arg(normalizedContent));

        if (!node->children.empty()) {
            std::vector<bool> nextAncestors = ancestorIsLast;
            if (indentLevel > 0) {
                nextAncestors.push_back(isLastChild);
            }
            sb.append(rebuildTextFromTree(node->children, indentLevel + 1, useUnicodeTree, indentDescriptions, "", nextAncestors,
                                          nextNestingLevel, effectiveDelimiter, autoPopulateTemplate, pointerTypeTemplate, indentPrefix,
                                          childPipeLevels));
        }
    }
    return sb;
}

QString CodeNoteHierarchyEngine::rebuildTextFromTree(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes, int indentLevel,
                                                     const QString& style, bool indentDescriptions, const QString& headerComment,
                                                     std::vector<bool> ancestorIsLast, int parentNestingLevel,
                                                     const QString& delimiterSuffix, bool autoPopulateTemplate,
                                                     const QString& pointerTypeTemplate, const QString& indentPrefix,
                                                     const std::vector<int>& ancestorPipeLevels) {
    bool useUnicode = style.startsWith("Unicode Tree", Qt::CaseInsensitive);
    return rebuildTextFromTree(nodes, indentLevel, useUnicode, indentDescriptions, headerComment, ancestorIsLast, parentNestingLevel,
                               delimiterSuffix, autoPopulateTemplate, pointerTypeTemplate, indentPrefix, ancestorPipeLevels);
}

void CodeNoteHierarchyEngine::parseSizeAndDescription(const QString& rawDesc, QString& outSize, QString& outCleanDesc) {
    QString trimmed = rawDesc.trimmed();
    outSize.clear();
    outCleanDesc = trimmed;

    static const QRegularExpression bracketRx(R"(^\[([^\]]+)\]\s*(.*)$)");
    auto match = bracketRx.match(trimmed);
    if (match.hasMatch()) {
        QString tag = match.captured(1).trimmed();
        // Validate whether the bracket represents a memory size, data type, bitfield, mask, or byte span
        static const QRegularExpression sizePatternRx(
            R"((\d+-bit|\d+\s*x\s*\d+\s*bytes|\d+\s*bytes|float|double|byte|bit\d*|pointer|\&|lower|upper|mbf|ascii))",
            QRegularExpression::CaseInsensitiveOption);
        if (sizePatternRx.match(tag).hasMatch()) {
            outSize = tag;
            outCleanDesc = match.captured(2).trimmed();
        }
    }
}

bool CodeNoteHierarchyEngine::parseArrayDimensionsFromText(const QString& text, uint32_t& outTotalBytes, uint32_t& outStride) {
    outTotalBytes = 0;
    outStride = 0;

    static const QRegularExpression arrayDimRx(R"((?:\[)?(?:(\d+)\s*x\s*(\d+)|(\d+))\s*bytes(?:\])?)",
                                               QRegularExpression::CaseInsensitiveOption);
    auto match = arrayDimRx.match(text);
    if (!match.hasMatch())
        return false;

    if (!match.captured(1).isEmpty() && !match.captured(2).isEmpty()) {
        uint32_t count = match.captured(1).toUInt();
        uint32_t stride = match.captured(2).toUInt();
        outTotalBytes = count * stride;
        outStride = stride;
        return outTotalBytes > 0;
    }
    if (!match.captured(3).isEmpty()) {
        outTotalBytes = match.captured(3).toUInt();
        outStride = 0;
        return outTotalBytes > 0;
    }
    return false;
}

uint32_t CodeNoteHierarchyEngine::extractMaskValueFromText(const QString& text) {
    static const QRegularExpression maskRx(R"(\&\s*(?:0x([0-9a-fA-F]+)|(\d+)))");
    auto match = maskRx.match(text);
    if (match.hasMatch()) {
        bool ok = false;
        if (!match.captured(1).isEmpty()) {
            uint32_t val = match.captured(1).toUInt(&ok, 16);
            if (ok && val != 0)
                return val;
        } else if (!match.captured(2).isEmpty()) {
            uint32_t val = match.captured(2).toUInt(&ok, 10);
            if (ok && val != 0)
                return val;
        }
    }
    return 0;
}

uint32_t CodeNoteHierarchyEngine::resolveVarSizeFromTag(const QString& sizeTag) {
    QString tagLower = sizeTag.trimmed().toLower();
    if (tagLower.startsWith('[') && tagLower.endsWith(']')) {
        tagLower = tagLower.mid(1, tagLower.length() - 2).trimmed();
    }

    if (tagLower.startsWith("8-bit") || tagLower == "8bit" || tagLower == "byte" || tagLower.startsWith("bit") ||
        tagLower.contains("bitflag") || tagLower == "lower4" || tagLower == "upper4") {
        return 1;
    }
    if (tagLower.startsWith("16-bit") || tagLower == "16bit" || tagLower == "short") {
        return 2;
    }
    if (tagLower.startsWith("24-bit") || tagLower == "24bit") {
        return 3;
    }
    if (tagLower.startsWith("64-bit") || tagLower == "64bit" || tagLower.contains("double")) {
        return 8;
    }
    return 4;
}

bool CodeNoteHierarchyEngine::parseOffsetLine(const QString& content, QString& outRawOffsetToken, int32_t& outOffsetValue,
                                              bool& outIsArrayElement, bool& outIsArrayChild, QString& outDelimiter, QString& outDesc) {
    static const QRegularExpression offsetRx("^((?:\\|[\\+\\-]?|[\\+\\-])0x[0-9a-fA-F]+)(?:([=:\\s\\|]+)(.*))?$",
                                             QRegularExpression::CaseInsensitiveOption);
    auto match = offsetRx.match(content.trimmed());
    if (!match.hasMatch())
        return false;

    outRawOffsetToken = match.captured(1);
    outIsArrayChild = outRawOffsetToken.startsWith("|+") || outRawOffsetToken.startsWith("|-");
    outIsArrayElement = !outIsArrayChild && outRawOffsetToken.startsWith('|');

    QString stripped = (outIsArrayChild || outIsArrayElement) ? outRawOffsetToken.mid(1) : outRawOffsetToken;
    bool neg = stripped.startsWith('-');
    if (stripped.startsWith('-') || stripped.startsWith('+')) {
        stripped = stripped.mid(1);
    }
    if (stripped.startsWith("0x", Qt::CaseInsensitive)) {
        stripped = stripped.mid(2);
    }

    bool ok = false;
    uint32_t absVal = stripped.toUInt(&ok, 16);
    outOffsetValue = ok ? (neg ? -static_cast<int32_t>(absVal) : static_cast<int32_t>(absVal)) : 0;

    outDelimiter = match.captured(2).trimmed();
    if (outDelimiter.isEmpty())
        outDelimiter = "=";
    outDesc = match.captured(3).trimmed();
    return true;
}

} // namespace PointerFinder2::Core

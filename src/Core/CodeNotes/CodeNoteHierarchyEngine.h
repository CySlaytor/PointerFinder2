#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>
#include <memory>
#include <vector>

namespace PointerFinder2::Core {

struct CodeNoteNode {
    QString content;
    std::vector<std::shared_ptr<CodeNoteNode>> children;
    int originalIndex = 0;
};

// Dedicated engine that parses, merges, sorts, and reformats multiline
// hierarchical code notes independently of UI presentation controls.
class CodeNoteHierarchyEngine {
  public:
    static std::vector<std::shared_ptr<CodeNoteNode>> parseLinesToTree(const QStringList& lines, QString& outHeaderComment);

    static std::vector<std::shared_ptr<CodeNoteNode>> mergeTree(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes);

    static std::vector<std::shared_ptr<CodeNoteNode>> sortNodes(std::vector<std::shared_ptr<CodeNoteNode>>& nodes);

    static QString rebuildTextFromTree(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes, int indentLevel, bool useUnicodeTree,
                                       bool indentDescriptions, const QString& headerComment = "", std::vector<bool> ancestorIsLast = {},
                                       int parentNestingLevel = 0, const QString& delimiterSuffix = "", bool autoPopulateTemplate = false,
                                       const QString& pointerTypeTemplate = "", const QString& indentPrefix = "",
                                       const std::vector<int>& ancestorPipeLevels = {});

    static QString rebuildTextFromTree(const std::vector<std::shared_ptr<CodeNoteNode>>& nodes, int indentLevel, const QString& style,
                                       bool indentDescriptions, const QString& headerComment = "", std::vector<bool> ancestorIsLast = {},
                                       int parentNestingLevel = 0, const QString& delimiterSuffix = "", bool autoPopulateTemplate = false,
                                       const QString& pointerTypeTemplate = "", const QString& indentPrefix = "",
                                       const std::vector<int>& ancestorPipeLevels = {});

    static void parseSizeAndDescription(const QString& rawDesc, QString& outSize, QString& outCleanDesc);
    static bool parseArrayDimensionsFromText(const QString& text, uint32_t& outTotalBytes, uint32_t& outStride);
    static uint32_t extractMaskValueFromText(const QString& text);
    static uint32_t resolveVarSizeFromTag(const QString& sizeTag);
    static bool parseOffsetLine(const QString& content, QString& outRawOffsetToken, int32_t& outOffsetValue, bool& outIsArrayElement,
                                bool& outIsArrayChild, QString& outDelimiter, QString& outDesc);
};

} // namespace PointerFinder2::Core

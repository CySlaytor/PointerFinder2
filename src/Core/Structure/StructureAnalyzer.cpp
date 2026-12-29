#include "StructureAnalyzer.h"

#include "../Common/EndianUtils.h"

#include <cmath>
#include <cstring>

namespace PointerFinder2::Core {

std::optional<uint32_t> StructureAnalyzer::readMemoryDword(uint32_t address, Emulators::IEmulatorManager* manager,
                                                           const std::vector<uint8_t>& snapshotMemory) {
    if (!manager)
        return std::nullopt;

    auto [normAddr, wasNorm] = manager->normalizeAddressForRead(address);

    if (!snapshotMemory.empty()) {
        int64_t indexInDump = manager->getIndexForStateDump(normAddr);
        if (indexInDump >= 0 && indexInDump + 3 < static_cast<int64_t>(snapshotMemory.size())) {
            uint32_t val = 0;
            std::memcpy(&val, &snapshotMemory[indexInDump], 4);
            if (manager->getRetroAchievementsPrefix() == "G") {
                val = swapEndian32(val);
            }
            return val;
        }
    }

    return manager->readUInt32(normAddr);
}

ScopeMatch StructureAnalyzer::findBestScopeForAddress(uint32_t selectedAddr, uint32_t rootBaseAddress,
                                                      const std::vector<ScopeCandidate>& scopes, Emulators::IEmulatorManager* manager,
                                                      const std::vector<uint8_t>& snapshotMemory, bool rootIsArray,
                                                      uint32_t rootArraySize, bool rootPointerIsArray, void* preferredScopeIdentifier) {
    ScopeMatch best;
    if (!manager || selectedAddr == 0 || rootBaseAddress == 0)
        return best;

    uint32_t base = manager->unnormalizeAddress(QString::number(rootBaseAddress, 16));
    if (base == 0)
        return best;

    // Check if the selected address is the root base address itself (e.g. root pointer)
    if (!rootIsArray && selectedAddr >= base && selectedAddr < base + 4) {
        best.scopeIdentifier = nullptr;
        best.baseAddress = base;
        best.offset = static_cast<int32_t>(selectedAddr - base);
        best.depth = 0;
        best.isValid = true;
        best.isArrayScope = false;
        return best;
    }

    uint32_t initialParentBase = base;

    // When the root address itself is declared as a static array, do not dereference
    // the address as a pointer. The array elements reside directly starting at 'base'.
    if (!rootIsArray) {
        auto basePtr = readMemoryDword(base, manager, snapshotMemory);
        if (basePtr.has_value() && manager->isValidPointerTarget(basePtr.value())) {
            initialParentBase = manager->unnormalizeAddress(QString::number(basePtr.value(), 16));
        }
    }

    std::vector<ScopeCandidate> allScopes;
    allScopes.push_back({nullptr, initialParentBase, 0, rootIsArray || rootPointerIsArray, rootArraySize, false});
    allScopes.insert(allScopes.end(), scopes.begin(), scopes.end());

    constexpr uint32_t MAX_STRUCT_SPAN = 0x10000; // 64 KB struct span
    bool hasBest = false;
    uint32_t smallestOffset = 0xFFFFFFFF;
    bool bestIsPreferred = false;
    bool bestIsBoundedArray = false;
    int maxDepthMatched = -1;
    bool bestIsConcrete = false;

    for (const auto& scope : allScopes) {
        bool isBoundedArray = (scope.isArrayScope && scope.arraySize > 0);
        if (isBoundedArray) {
            // Address falls strictly within defined array boundaries
            if (selectedAddr < scope.targetBase || selectedAddr >= scope.targetBase + scope.arraySize) {
                continue;
            }
        } else if (selectedAddr < scope.targetBase || (selectedAddr - scope.targetBase) >= MAX_STRUCT_SPAN) {
            continue;
        }

        uint32_t delta = selectedAddr - scope.targetBase;
        bool isPreferred = (preferredScopeIdentifier != nullptr && scope.identifier == preferredScopeIdentifier);
        bool isConcrete = !scope.isDynamicProjection;

        bool isBetter = false;
        if (!hasBest) {
            isBetter = true;
        } else if (delta != smallestOffset) {
            isBetter = (delta < smallestOffset);
        } else if (isPreferred != bestIsPreferred) {
            isBetter = isPreferred;
        } else if (isBoundedArray != bestIsBoundedArray) {
            isBetter = isBoundedArray;
        } else if (scope.depth != maxDepthMatched) {
            isBetter = (scope.depth > maxDepthMatched);
        } else if (isConcrete != bestIsConcrete) {
            isBetter = isConcrete;
        }

        if (isBetter) {
            hasBest = true;
            smallestOffset = delta;
            bestIsPreferred = isPreferred;
            bestIsBoundedArray = isBoundedArray;
            maxDepthMatched = scope.depth;
            bestIsConcrete = isConcrete;

            best.scopeIdentifier = scope.identifier;
            best.baseAddress = scope.targetBase;
            best.offset = static_cast<int32_t>(delta);
            best.depth = scope.depth;
            best.isValid = true;
            best.isArrayScope = scope.isArrayScope;
            best.isDynamicProjection = scope.isDynamicProjection;
        }
    }

    return best;
}

QString StructureAnalyzer::suggestDefaultType(uint32_t address, Emulators::IEmulatorManager* manager,
                                              const std::vector<uint8_t>& snapshotMemory) {
    auto valOpt = readMemoryDword(address, manager, snapshotMemory);
    if (!valOpt.has_value())
        return "[32-bit] Variable";

    uint32_t rawVal = valOpt.value();
    if (rawVal != 0 && manager && manager->isValidPointerTarget(rawVal)) {
        return manager->getPlatformPointerTypeDescription(rawVal);
    }

    float fVal;
    std::memcpy(&fVal, &rawVal, 4);
    if (!std::isnan(fVal) && !std::isinf(fVal) && std::abs(fVal) >= 0.0001f && std::abs(fVal) <= 1000000.0f) {
        return "[Float] Variable";
    }

    return "[32-bit] Variable";
}

} // namespace PointerFinder2::Core

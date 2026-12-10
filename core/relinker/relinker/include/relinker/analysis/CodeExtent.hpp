#ifndef RELINKER_ANALYSIS_CODEEXTENT_HPP
#define RELINKER_ANALYSIS_CODEEXTENT_HPP

#include <relinker/domain/Types.hpp>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

namespace Relinker {

struct CodeLayout {
    std::vector<ProgramHeader> Headers;
    std::map<VirtualAddress, VirtualAddress> DataRanges;
    std::vector<VirtualAddress> JumpTargets;
};

// An executable keeps its PLT right after the last function; a shared module may keep it elsewhere (the retail
// modules put it at the start of the code), so with requirePlt false a PLT that is not found there is not an error.
CodeLayout AnalyzeCodeLayout(const std::vector<std::uint8_t>& bytes, const std::vector<ProgramHeader>& headers, VirtualAddress gotAddress, ByteCount jumpRelocationBytes, bool requirePlt = true);

std::vector<std::pair<std::size_t, std::size_t>> SkipRangesWithin(const std::map<VirtualAddress, VirtualAddress>& ranges, VirtualAddress begin, ByteCount size);

}

#endif

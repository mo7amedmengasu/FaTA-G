#pragma once

#include "diagnostics/errors.hpp"
#include "domain/gate_type.hpp"

#include <string>
#include <variant>
#include <vector>

namespace fatag {

struct NetName {
    std::string name;
    SourceLocation location;
};

struct PrimaryInputDeclaration {
    NetName net;
    SourceLocation location; // INPUT keyword.
};

struct PrimaryOutputDeclaration {
    NetName net;
    SourceLocation location; // OUTPUT keyword.
};

struct GateDeclaration {
    GateType type;
    NetName output; // Also marks the beginning of the declaration.
    std::vector<NetName> inputs;
    SourceLocation typeLocation;
};

using Declaration = std::variant<PrimaryInputDeclaration, PrimaryOutputDeclaration, GateDeclaration>;

struct ParsedNetlist {
    std::vector<Declaration> declarations; // Source order across all declaration types.
    SourceLocation endOfFile;
};

} // namespace fatag

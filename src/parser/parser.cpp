#include "parser.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace fatag {
namespace {

[[noreturn]] void fail(ErrorCode code, const Token& token, std::string_view message)
{
    throw ParseError(code, token.line, token.column, message);
}

bool isWord(TokenType type)
{
    return type == TokenType::IDENTIFIER || type == TokenType::INPUT ||
           type == TokenType::OUTPUT || type == TokenType::GATE_TYPE;
}

[[noreturn]] void reportCycle(const Circuit& circuit, const std::vector<std::size_t>& remaining)
{
    const auto first = std::find_if(remaining.begin(), remaining.end(),
                                    [](std::size_t count) { return count != 0; });
    GateId id = static_cast<GateId>(first - remaining.begin());
    std::vector<bool> visited(circuit.gates.size());

    // Every unprocessed gate has an unprocessed predecessor. Follow those
    // predecessors until a gate repeats so the diagnostic points into the cycle.
    while (!visited[id]) {
        visited[id] = true;
        for (NetId input : circuit.gates[id].inputs) {
            const auto driver = circuit.nets[input].driver;
            if (driver && remaining[*driver] != 0) {
                id = *driver;
                break;
            }
        }
    }

    const Gate& gate = circuit.gates[id];
    throw ParseError(ErrorCode::CombinationalLoop, gate.line, gate.column,
                     "combinational loop through net '" + circuit.nets[gate.output].name + "'");
}

void levelize(Circuit& circuit)
{
    std::vector<std::size_t> remaining(circuit.gates.size());
    auto& order = circuit.topologicalOrder;
    order.reserve(circuit.gates.size());

    for (GateId id = 0; id < circuit.gates.size(); ++id) {
        for (NetId input : circuit.gates[id].inputs) {
            if (circuit.nets[input].driver) {
                ++remaining[id];
            }
        }
        if (remaining[id] == 0) {
            order.push_back(id);
        }
    }

    // The topological order also serves as the queue of ready gates.
    for (std::size_t index = 0; index < order.size(); ++index) {
        const Gate& gate = circuit.gates[order[index]];
        Net& output = circuit.nets[gate.output];
        for (NetId input : gate.inputs) {
            output.level = std::max(output.level, circuit.nets[input].level + 1);
        }
        circuit.depth = std::max(circuit.depth, output.level);

        for (const InputPin& sink : output.fanout) {
            if (--remaining[sink.gate] == 0) {
                order.push_back(sink.gate);
            }
        }
    }

    if (order.size() != circuit.gates.size()) {
        reportCycle(circuit, remaining);
    }
}

class NetlistParser {
public:
    explicit NetlistParser(std::istream& input) : scanner_(input), current_(scanner_.next())
    {
    }

    Circuit parse()
    {
        while (current_.type != TokenType::END_OF_FILE) {
            if (!match(TokenType::NEWLINE)) {
                parseStatement();
            }
        }

        if (circuit_.primaryInputs.empty() || outputNames_.empty()) {
            fail(ErrorCode::MissingDeclaration, current_,
                 "netlist requires at least one INPUT and one OUTPUT");
        }

        resolveConnections();
        levelize(circuit_);
        return std::move(circuit_);
    }

private:
    bool match(TokenType type)
    {
        if (current_.type != type) {
            return false;
        }
        current_ = scanner_.next();
        return true;
    }

    void expect(TokenType type, std::string_view message)
    {
        if (!match(type)) {
            fail(ErrorCode::MalformedLine, current_, message);
        }
    }

    Token readWord(std::string_view message)
    {
        if (!isWord(current_.type)) {
            fail(ErrorCode::MalformedLine, current_, message);
        }
        Token word = std::move(current_);
        current_ = scanner_.next();
        return word;
    }

    void expectLineEnd() const
    {
        if (current_.type != TokenType::NEWLINE && current_.type != TokenType::END_OF_FILE) {
            fail(ErrorCode::MalformedLine, current_, "expected end of line");
        }
    }

    void parseStatement()
    {
        const Token first = readWord("expected INPUT, OUTPUT or gate output net");
        const bool declaration = first.type == TokenType::INPUT || first.type == TokenType::OUTPUT;
        if (declaration && current_.type != TokenType::EQUAL) {
            parseDeclaration(first.type);
        } else if (current_.type == TokenType::LEFT_PAREN && matchesKeyword(first.lexeme, "DFF")) {
            fail(ErrorCode::UnsupportedConstruct, first, "DFF is unsupported in combinational BENCH");
        } else {
            parseGate(first);
        }
    }

    void parseDeclaration(TokenType type)
    {
        expect(TokenType::LEFT_PAREN, "expected '(' after declaration keyword");
        Token name = readWord("expected a net name");
        expect(TokenType::RIGHT_PAREN, "expected ')' after net name");
        expectLineEnd();

        if (type == TokenType::INPUT) {
            circuit_.primaryInputs.push_back(declareNet(name, std::nullopt));
            return;
        }

        if (!declaredOutputs_.insert(name.lexeme).second) {
            fail(ErrorCode::DuplicateDeclaration, name, "duplicate OUTPUT declaration for '" +
                                                        name.lexeme + "'");
        }
        outputNames_.push_back(std::move(name));
    }

    void parseGate(const Token& output)
    {
        expect(TokenType::EQUAL, "expected '=' after gate output net");
        const Token name = readWord("expected a gate type");
        expect(TokenType::LEFT_PAREN, "expected '(' after gate type");
        std::vector<Token> arguments = parseArgumentList();
        expect(TokenType::RIGHT_PAREN, "expected ')' after gate inputs");
        expectLineEnd();

        if (matchesKeyword(name.lexeme, "DFF")) {
            fail(ErrorCode::UnsupportedConstruct, name, "DFF is unsupported in combinational BENCH");
        }
        const auto type = findGateType(name.lexeme);
        if (!type) {
            fail(ErrorCode::UnknownGate, name, "unknown gate type '" + name.lexeme + "'");
        }

        const bool unary = *type == GateType::NOT || *type == GateType::BUFF;
        if (unary ? arguments.size() != 1 : arguments.size() < 2) {
            fail(ErrorCode::WrongInputCount, name, "'" + name.lexeme + "'" +
                 (unary ? " requires exactly one input" : " requires at least two inputs"));
        }

        const NetId net = declareNet(output, circuit_.gates.size());
        circuit_.gates.push_back({*type, net, {}, output.line, output.column});
        gateInputs_.push_back(std::move(arguments));
    }

    std::vector<Token> parseArgumentList()
    {
        std::vector<Token> arguments;
        if (current_.type != TokenType::RIGHT_PAREN) {
            do {
                arguments.push_back(readWord("expected a gate input net"));
            } while (match(TokenType::COMMA));
        }
        return arguments;
    }

    NetId declareNet(const Token& name, std::optional<GateId> driver)
    {
        const NetId id = circuit_.nets.size();
        const auto [entry, inserted] = netIds_.emplace(name.lexeme, id);
        if (!inserted) {
            if (!driver && !circuit_.nets[entry->second].driver) {
                fail(ErrorCode::DuplicateDeclaration, name, "duplicate INPUT declaration for '" +
                                                            name.lexeme + "'");
            }
            fail(ErrorCode::DuplicateDriver, name, "duplicate driver for net '" + name.lexeme + "'");
        }
        circuit_.nets.push_back({name.lexeme, driver, {}});
        return id;
    }

    NetId resolveNet(const Token& name, ErrorCode code, std::string_view description) const
    {
        const auto entry = netIds_.find(name.lexeme);
        if (entry == netIds_.end()) {
            fail(code, name, std::string(description) + " '" + name.lexeme + "'");
        }
        return entry->second;
    }

    void resolveConnections()
    {
        for (GateId id = 0; id < circuit_.gates.size(); ++id) {
            Gate& gate = circuit_.gates[id];
            gate.inputs.reserve(gateInputs_[id].size());
            for (const Token& name : gateInputs_[id]) {
                const NetId input = resolveNet(name, ErrorCode::UndrivenNet, "undriven input net");
                circuit_.nets[input].fanout.push_back({id, gate.inputs.size()});
                gate.inputs.push_back(input);
            }
        }

        for (const Token& name : outputNames_) {
            const NetId output = resolveNet(name, ErrorCode::MissingOutputNet, "unknown OUTPUT net");
            circuit_.nets[output].isPrimaryOutput = true;
            circuit_.primaryOutputs.push_back(output);
        }
    }

    Scanner scanner_;
    Token current_;
    Circuit circuit_;
    std::unordered_map<std::string, NetId> netIds_;
    std::unordered_set<std::string> declaredOutputs_;
    std::vector<Token> outputNames_;
    std::vector<std::vector<Token>> gateInputs_; // Unresolved input names, indexed by GateId.
};

} // namespace

Circuit parseNetlist(std::istream& input)
{
    return NetlistParser(input).parse();
}

} // namespace fatag

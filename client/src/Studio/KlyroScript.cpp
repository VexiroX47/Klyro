#include "KlyroScript.h"

#include <cmath>
#include <cstdlib>
#include <vector>

namespace {

enum class TokenType
{
    Identifier,
    String,
    Number,
    LeftParen,
    RightParen,
    Comma,
    Separator,
    End,
};

struct Token
{
    TokenType type = TokenType::End;
    std::string text;
    float number = 0.0f;
    size_t line = 1;
};

struct Statement
{
    std::string name;
    std::vector<Token> arguments;
    size_t line = 1;
};

bool IsIdentifierStart(char value)
{
    return (value >= 'a' && value <= 'z') ||
           (value >= 'A' && value <= 'Z') || value == '_';
}

bool IsIdentifierPart(char value)
{
    return IsIdentifierStart(value) || (value >= '0' && value <= '9');
}

bool Tokenize(const std::string& source, std::vector<Token>& tokens,
              std::string& error)
{
    if (source.size() > 16384)
    {
        error = "Script exceeds the 16 KB limit";
        return false;
    }

    size_t line = 1;
    for (size_t index = 0; index < source.size();)
    {
        const char current = source[index];
        if (current == ' ' || current == '\t')
        {
            ++index;
            continue;
        }
        if (current == '\r')
        {
            ++index;
            continue;
        }
        if (current == '\n' || current == ';')
        {
            tokens.push_back({TokenType::Separator, {}, 0.0f, line});
            if (current == '\n')
                ++line;
            ++index;
            continue;
        }
        if (current == '-' && index + 1 < source.size() &&
            source[index + 1] == '-')
        {
            while (index < source.size() && source[index] != '\n')
                ++index;
            continue;
        }
        if (current == '(' || current == ')' || current == ',')
        {
            const TokenType type = current == '(' ? TokenType::LeftParen :
                                   current == ')' ? TokenType::RightParen :
                                                    TokenType::Comma;
            tokens.push_back({type, std::string(1, current), 0.0f, line});
            ++index;
            continue;
        }
        if (current == '"')
        {
            const size_t tokenLine = line;
            ++index;
            std::string value;
            bool closed = false;
            while (index < source.size())
            {
                const char character = source[index++];
                if (character == '"')
                {
                    closed = true;
                    break;
                }
                if (character == '\n')
                {
                    ++line;
                    error = "Line " + std::to_string(tokenLine) +
                        ": string literals cannot span lines";
                    return false;
                }
                if (character == '\\')
                {
                    if (index >= source.size())
                        break;
                    const char escaped = source[index++];
                    if (escaped == 'n')
                        value.push_back('\n');
                    else if (escaped == 't')
                        value.push_back('\t');
                    else if (escaped == '"' || escaped == '\\')
                        value.push_back(escaped);
                    else
                    {
                        error = "Line " + std::to_string(tokenLine) +
                            ": unsupported string escape";
                        return false;
                    }
                }
                else
                {
                    value.push_back(character);
                }
            }
            if (!closed)
            {
                error = "Line " + std::to_string(tokenLine) +
                    ": unterminated string";
                return false;
            }
            tokens.push_back({TokenType::String, std::move(value), 0.0f, tokenLine});
            continue;
        }
        if (IsIdentifierStart(current))
        {
            const size_t start = index++;
            while (index < source.size() && IsIdentifierPart(source[index]))
                ++index;
            tokens.push_back({
                TokenType::Identifier, source.substr(start, index - start),
                0.0f, line,
            });
            continue;
        }
        if ((current >= '0' && current <= '9') ||
            ((current == '-' || current == '+') && index + 1 < source.size() &&
             ((source[index + 1] >= '0' && source[index + 1] <= '9') ||
              source[index + 1] == '.')) ||
            (current == '.' && index + 1 < source.size() &&
             source[index + 1] >= '0' && source[index + 1] <= '9'))
        {
            const size_t start = index;
            char* end = nullptr;
            const float value = std::strtof(source.c_str() + index, &end);
            if (end == source.c_str() + index || !std::isfinite(value))
            {
                error = "Line " + std::to_string(line) +
                    ": invalid numeric literal";
                return false;
            }
            index = static_cast<size_t>(end - source.c_str());
            tokens.push_back({
                TokenType::Number, source.substr(start, index - start), value, line,
            });
            continue;
        }

        error = "Line " + std::to_string(line) + ": unexpected character";
        return false;
    }

    tokens.push_back({TokenType::End, {}, 0.0f, line});
    return true;
}

bool ParseStatements(const std::vector<Token>& tokens,
                     std::vector<Statement>& statements, std::string& error)
{
    size_t index = 0;
    auto fail = [&](size_t line, const std::string& message)
    {
        error = "Line " + std::to_string(line) + ": " + message;
        return false;
    };

    while (tokens[index].type != TokenType::End)
    {
        if (tokens[index].type == TokenType::Separator)
        {
            ++index;
            continue;
        }
        if (tokens[index].type != TokenType::Identifier)
            return fail(tokens[index].line, "expected a function name");

        Statement statement;
        statement.name = tokens[index].text;
        statement.line = tokens[index].line;
        ++index;
        if (tokens[index].type != TokenType::LeftParen)
            return fail(statement.line, "expected '(' after function name");
        ++index;

        if (tokens[index].type != TokenType::RightParen)
        {
            while (true)
            {
                if (tokens[index].type != TokenType::String &&
                    tokens[index].type != TokenType::Number)
                    return fail(tokens[index].line, "expected a string or number argument");
                statement.arguments.push_back(tokens[index++]);
                if (tokens[index].type == TokenType::RightParen)
                    break;
                if (tokens[index].type != TokenType::Comma)
                    return fail(tokens[index].line, "expected ',' between arguments");
                ++index;
            }
        }
        ++index;
        if (tokens[index].type != TokenType::Separator &&
            tokens[index].type != TokenType::End)
            return fail(tokens[index].line, "expected a new line after the statement");
        if (statement.arguments.size() > 8)
            return fail(statement.line, "too many function arguments");
        statements.push_back(std::move(statement));
        if (statements.size() > 256)
            return fail(tokens[index].line, "script exceeds 256 statements");
    }
    return true;
}

StudioPart* FindPart(StudioProject& project, const std::string& name)
{
    for (StudioPart& part : project.parts)
    {
        if (part.name == name)
            return &part;
    }
    return nullptr;
}

bool HasArguments(const Statement& statement, size_t count,
                  std::string& error)
{
    if (statement.arguments.size() == count)
        return true;
    error = "Line " + std::to_string(statement.line) +
        ": " + statement.name + " expects " + std::to_string(count) +
        " arguments";
    return false;
}

bool ReadName(const Statement& statement, const std::vector<Token>& arguments,
              std::string& name, std::string& error)
{
    if (arguments.empty() || arguments[0].type != TokenType::String ||
        arguments[0].text.empty() || arguments[0].text.size() > 48)
    {
        error = "Line " + std::to_string(statement.line) +
            ": the first argument must be a non-empty part name";
        return false;
    }
    for (unsigned char character : arguments[0].text)
    {
        if (character < 0x20 || character == 0x7f)
        {
            error = "Line " + std::to_string(statement.line) +
                ": part names cannot contain control characters";
            return false;
        }
    }
    name = arguments[0].text;
    return true;
}

bool ReadNumbers(const Statement& statement, size_t first,
                glm::vec3& result, std::string& error)
{
    for (size_t i = 0; i < 3; ++i)
    {
        const Token& token = statement.arguments[first + i];
        if (token.type != TokenType::Number)
        {
            error = "Line " + std::to_string(statement.line) +
                ": expected numeric vector values";
            return false;
        }
        result[static_cast<glm::length_t>(i)] = token.number;
    }
    return true;
}

}

KlyroScriptResult RunKlyroScript(StudioProject& project)
{
    KlyroScriptResult result;
    std::vector<Token> tokens;
    if (!Tokenize(project.script, tokens, result.error))
        return result;

    std::vector<Statement> statements;
    if (!ParseStatements(tokens, statements, result.error))
        return result;

    for (const Statement& statement : statements)
    {
        const auto& arguments = statement.arguments;
        if (statement.name == "print")
        {
            if (!HasArguments(statement, 1, result.error))
                return result;
            if (arguments[0].type != TokenType::String)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": print expects a string";
                return result;
            }
            if (!result.output.empty())
                result.output.push_back('\n');
            result.output += arguments[0].text;
            if (result.output.size() > 4096)
            {
                result.error = "Script output exceeds the 4 KB limit";
                return result;
            }
            continue;
        }

        if (statement.name == "remove")
        {
            if (!HasArguments(statement, 1, result.error))
                return result;
            std::string name;
            if (!ReadName(statement, arguments, name, result.error))
                return result;
            bool removed = false;
            for (auto part = project.parts.begin(); part != project.parts.end(); ++part)
            {
                if (part->name == name)
                {
                    project.parts.erase(part);
                    removed = true;
                    break;
                }
            }
            if (removed)
                continue;
            result.error = "Line " + std::to_string(statement.line) +
                ": no part named '" + name + "'";
            return result;
        }

        if (statement.name == "part")
        {
            if (!HasArguments(statement, 7, result.error))
                return result;
            std::string name;
            if (!ReadName(statement, arguments, name, result.error))
                return result;
            if (FindPart(project, name))
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": a part with that name already exists";
                return result;
            }
            if (project.parts.size() >= 256)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": project has reached the 256-part limit";
                return result;
            }
            StudioPart part;
            part.name = std::move(name);
            if (!ReadNumbers(statement, 1, part.position, result.error) ||
                !ReadNumbers(statement, 4, part.size, result.error))
                return result;
            if (part.position.x < -10000.0f || part.position.x > 10000.0f ||
                part.position.y < -10000.0f || part.position.y > 10000.0f ||
                part.position.z < -10000.0f || part.position.z > 10000.0f)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": position values must be between -10000 and 10000";
                return result;
            }
            if (part.size.x <= 0.05f || part.size.y <= 0.05f ||
                part.size.z <= 0.05f || part.size.x > 1000.0f ||
                part.size.y > 1000.0f || part.size.z > 1000.0f)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": part size must be between 0.05 and 1000";
                return result;
            }
            project.parts.push_back(std::move(part));
            continue;
        }

        if (statement.name != "move" && statement.name != "resize" &&
            statement.name != "rotate" && statement.name != "color")
        {
            result.error = "Line " + std::to_string(statement.line) +
                ": unknown function '" + statement.name + "'";
            return result;
        }
        if (!HasArguments(statement, 4, result.error))
            return result;
        std::string name;
        if (!ReadName(statement, arguments, name, result.error))
            return result;
        StudioPart* part = FindPart(project, name);
        if (!part)
        {
            result.error = "Line " + std::to_string(statement.line) +
                ": no part named '" + name + "'";
            return result;
        }
        glm::vec3 value;
        if (!ReadNumbers(statement, 1, value, result.error))
            return result;

        if (statement.name == "move")
        {
            if (value.x < -10000.0f || value.x > 10000.0f ||
                value.y < -10000.0f || value.y > 10000.0f ||
                value.z < -10000.0f || value.z > 10000.0f)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": position values must be between -10000 and 10000";
                return result;
            }
            part->position = value;
        }
        else if (statement.name == "resize")
        {
            if (value.x <= 0.05f || value.y <= 0.05f || value.z <= 0.05f ||
                value.x > 1000.0f || value.y > 1000.0f || value.z > 1000.0f)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": size values must be between 0.05 and 1000";
                return result;
            }
            part->size = value;
        }
        else if (statement.name == "rotate")
        {
            if (value.x < -36000.0f || value.x > 36000.0f ||
                value.y < -36000.0f || value.y > 36000.0f ||
                value.z < -36000.0f || value.z > 36000.0f)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": rotation values must be between -36000 and 36000";
                return result;
            }
            part->rotation = value;
        }
        else
        {
            if (value.x < 0.0f || value.x > 1.0f ||
                value.y < 0.0f || value.y > 1.0f ||
                value.z < 0.0f || value.z > 1.0f)
            {
                result.error = "Line " + std::to_string(statement.line) +
                    ": color channels must be between 0 and 1";
                return result;
            }
            part->color = value;
        }
    }

    StudioProject validatedProject;
    if (!StudioProject::FromJson(project.ToJson(), validatedProject, result.error))
    {
        result.error = "Script produced an invalid project: " + result.error;
        return result;
    }

    result.ok = true;
    return result;
}

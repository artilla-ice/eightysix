#include "UI/SyntaxHighlight.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

#include "imgui.h"

namespace eighty::ui {

// ---------------------------------------------------------------------------
// Keyword / type sets
// ---------------------------------------------------------------------------

static const std::unordered_set<std::string>& JavaKeywords() {
    static const std::unordered_set<std::string> kw = {
        "public", "private", "protected", "static", "final", "void",
        "class", "interface", "extends", "implements", "return",
        "if", "else", "for", "while", "do", "switch", "case",
        "break", "continue", "new", "this", "super",
        "try", "catch", "finally", "throw", "throws",
        "import", "package",
        "int", "long", "double", "float", "boolean", "char", "byte", "short",
        "null", "true", "false",
        "abstract", "synchronized", "volatile", "transient", "native",
        "enum", "instanceof", "assert", "default"
    };
    return kw;
}

static const std::unordered_set<std::string>& JavaTypes() {
    static const std::unordered_set<std::string> ty = {
        "String", "Integer", "Long", "Double", "Float", "Boolean",
        "Character", "Byte", "Short", "Object", "List", "Map",
        "Set", "ArrayList", "HashMap", "HashSet", "Optional",
        "Void", "Class", "Exception", "Throwable", "Override"
    };
    return ty;
}

static const std::unordered_set<std::string>& TypeScriptKeywords() {
    static const std::unordered_set<std::string> kw = {
        "const", "let", "var", "function", "return",
        "if", "else", "for", "while", "do", "switch", "case",
        "break", "continue", "class", "extends", "implements",
        "interface", "type", "enum", "namespace",
        "import", "export", "from", "default",
        "new", "this", "super",
        "try", "catch", "finally", "throw",
        "async", "await", "yield", "of", "in",
        "typeof", "instanceof", "void",
        "null", "undefined", "true", "false",
        "as", "is", "keyof", "infer", "declare", "module",
        "abstract", "public", "private", "protected", "static", "readonly"
    };
    return kw;
}

static const std::unordered_set<std::string>& TypeScriptTypes() {
    static const std::unordered_set<std::string> ty = {
        "number", "string", "boolean", "any", "never",
        "unknown", "object", "symbol", "bigint",
        "Array", "Promise", "Record", "Partial", "Required",
        "Readonly", "Pick", "Omit", "Exclude", "Extract",
        "Map", "Set", "Date", "RegExp", "Error"
    };
    return ty;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static std::string ToLower(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

static bool IsIdentChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

static bool IsDigitStart(char c, char next) {
    if (std::isdigit(static_cast<unsigned char>(c))) return true;
    if (c == '.' && std::isdigit(static_cast<unsigned char>(next))) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Public helpers
// ---------------------------------------------------------------------------

const ImVec4& ColorForToken(Token::Kind kind, const HighlightColors& colors) {
    switch (kind) {
        case Token::Kind::Keyword:      return colors.keyword;
        case Token::Kind::TypeOrBuiltin:return colors.typeBuiltin;
        case Token::Kind::StringLiteral:return colors.stringLit;
        case Token::Kind::Comment:      return colors.comment;
        case Token::Kind::Number:       return colors.number;
        case Token::Kind::Plain:
        default:                        return colors.plain;
    }
}

Language DetectLanguage(const std::string& tag) {
    std::string lower = ToLower(tag);
    // Trim whitespace
    while (!lower.empty() && std::isspace(static_cast<unsigned char>(lower.front())))
        lower.erase(lower.begin());
    while (!lower.empty() && std::isspace(static_cast<unsigned char>(lower.back())))
        lower.pop_back();

    if (lower == "java") return Language::Java;
    if (lower == "typescript" || lower == "ts") return Language::TypeScript;
    return Language::None;
}

// ---------------------------------------------------------------------------
// Tokenizer
// ---------------------------------------------------------------------------

std::vector<Token> TokenizeLine(const std::string& line, Language lang, bool& inBlockComment) {
    std::vector<Token> tokens;

    const auto& keywords = (lang == Language::Java) ? JavaKeywords() : TypeScriptKeywords();
    const auto& types    = (lang == Language::Java) ? JavaTypes()    : TypeScriptTypes();

    size_t i = 0;
    const size_t len = line.size();

    while (i < len) {
        // ---- Inside a block comment from a previous line ----
        if (inBlockComment) {
            size_t start = i;
            while (i < len) {
                if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                    i += 2;
                    inBlockComment = false;
                    break;
                }
                ++i;
            }
            tokens.push_back({Token::Kind::Comment, line.substr(start, i - start)});
            continue;
        }

        char c = line[i];

        // ---- Whitespace: preserve as plain text ----
        if (std::isspace(static_cast<unsigned char>(c))) {
            size_t start = i;
            while (i < len && std::isspace(static_cast<unsigned char>(line[i])))
                ++i;
            tokens.push_back({Token::Kind::Plain, line.substr(start, i - start)});
            continue;
        }

        // ---- Single-line comment: // ----
        if (i + 1 < len && c == '/' && line[i + 1] == '/') {
            tokens.push_back({Token::Kind::Comment, line.substr(i)});
            i = len;
            continue;
        }

        // ---- Block comment start: /* ----
        if (i + 1 < len && c == '/' && line[i + 1] == '*') {
            size_t start = i;
            i += 2;
            bool closed = false;
            while (i < len) {
                if (i + 1 < len && line[i] == '*' && line[i + 1] == '/') {
                    i += 2;
                    closed = true;
                    break;
                }
                ++i;
            }
            if (!closed) inBlockComment = true;
            tokens.push_back({Token::Kind::Comment, line.substr(start, i - start)});
            continue;
        }

        // ---- String literals: " or ' ----
        if (c == '"' || c == '\'') {
            char quote = c;
            size_t start = i;
            ++i;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len) {
                    i += 2; // skip escaped character
                    continue;
                }
                if (line[i] == quote) {
                    ++i;
                    break;
                }
                ++i;
            }
            tokens.push_back({Token::Kind::StringLiteral, line.substr(start, i - start)});
            continue;
        }

        // ---- Template literal (TypeScript): ` ----
        if (c == '`' && lang == Language::TypeScript) {
            size_t start = i;
            ++i;
            while (i < len) {
                if (line[i] == '\\' && i + 1 < len) {
                    i += 2;
                    continue;
                }
                if (line[i] == '`') {
                    ++i;
                    break;
                }
                ++i;
            }
            tokens.push_back({Token::Kind::StringLiteral, line.substr(start, i - start)});
            continue;
        }

        // ---- Numbers ----
        char next = (i + 1 < len) ? line[i + 1] : '\0';
        if (IsDigitStart(c, next)) {
            size_t start = i;
            // Hex prefix
            if (c == '0' && i + 1 < len && (line[i + 1] == 'x' || line[i + 1] == 'X')) {
                i += 2;
                while (i < len && std::isxdigit(static_cast<unsigned char>(line[i])))
                    ++i;
            } else {
                // Integer or float
                while (i < len && (std::isdigit(static_cast<unsigned char>(line[i])) || line[i] == '.'))
                    ++i;
                // Exponent
                if (i < len && (line[i] == 'e' || line[i] == 'E')) {
                    ++i;
                    if (i < len && (line[i] == '+' || line[i] == '-')) ++i;
                    while (i < len && std::isdigit(static_cast<unsigned char>(line[i])))
                        ++i;
                }
            }
            // Numeric suffixes (f, d, l, L, n for BigInt, etc.)
            if (i < len && (line[i] == 'f' || line[i] == 'F' ||
                            line[i] == 'd' || line[i] == 'D' ||
                            line[i] == 'l' || line[i] == 'L' ||
                            line[i] == 'n')) {
                ++i;
            }
            tokens.push_back({Token::Kind::Number, line.substr(start, i - start)});
            continue;
        }

        // ---- Identifiers / keywords ----
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t start = i;
            while (i < len && IsIdentChar(line[i]))
                ++i;
            std::string word = line.substr(start, i - start);

            if (keywords.count(word)) {
                tokens.push_back({Token::Kind::Keyword, word});
            } else if (types.count(word)) {
                tokens.push_back({Token::Kind::TypeOrBuiltin, word});
            } else {
                tokens.push_back({Token::Kind::Plain, word});
            }
            continue;
        }

        // ---- Punctuation / operators: single char ----
        tokens.push_back({Token::Kind::Plain, std::string(1, c)});
        ++i;
    }

    return tokens;
}

// ---------------------------------------------------------------------------
// Text segment types used during parsing
// ---------------------------------------------------------------------------

namespace {

struct TextSegment {
    enum class Kind { PlainText, CodeBlock };
    Kind        kind;
    Language    lang;
    std::string content;
};

// Split the input into plain-text and code-block segments by looking for
// triple-backtick fences.
std::vector<TextSegment> ParseSegments(const std::string& text) {
    std::vector<TextSegment> segments;

    const std::string fence = "```";
    size_t pos = 0;
    const size_t len = text.size();

    while (pos < len) {
        // Look for the next opening fence.
        size_t fenceStart = text.find(fence, pos);
        if (fenceStart == std::string::npos) {
            // No more fences -- the rest is plain text.
            if (pos < len) {
                segments.push_back({TextSegment::Kind::PlainText, Language::None, text.substr(pos)});
            }
            break;
        }

        // Everything before the fence is plain text.
        if (fenceStart > pos) {
            segments.push_back({TextSegment::Kind::PlainText, Language::None, text.substr(pos, fenceStart - pos)});
        }

        // Move past the opening ```.
        size_t afterFence = fenceStart + fence.size();

        // Read the language tag (rest of the line after ```).
        size_t tagEnd = text.find('\n', afterFence);
        std::string tag;
        if (tagEnd == std::string::npos) {
            tag = text.substr(afterFence);
            afterFence = len;
        } else {
            tag = text.substr(afterFence, tagEnd - afterFence);
            afterFence = tagEnd + 1; // skip newline
        }

        Language lang = DetectLanguage(tag);

        // Find the closing fence.
        size_t closeStart = text.find(fence, afterFence);
        std::string codeContent;
        if (closeStart == std::string::npos) {
            // No closing fence -- treat rest as code.
            codeContent = text.substr(afterFence);
            pos = len;
        } else {
            codeContent = text.substr(afterFence, closeStart - afterFence);
            // Skip past closing ``` and any trailing newline.
            pos = closeStart + fence.size();
            if (pos < len && text[pos] == '\n') ++pos;
        }

        segments.push_back({TextSegment::Kind::CodeBlock, lang, codeContent});

        if (closeStart == std::string::npos) break;
    }

    return segments;
}

// ---------------------------------------------------------------------------
// Markdown table helpers
// ---------------------------------------------------------------------------

static bool IsTableLine(const std::string& line) {
    return line.find('|') != std::string::npos;
}

static bool IsTableSeparatorLine(const std::string& line) {
    bool hasDash = false;
    for (char c : line) {
        if (c == '-') hasDash = true;
        else if (c != '|' && c != ':' && c != ' ' && c != '\t') return false;
    }
    return hasDash;
}

static std::vector<std::string> SplitTableRow(const std::string& line) {
    std::vector<std::string> cells;
    std::istringstream ss(line);
    std::string cell;
    while (std::getline(ss, cell, '|')) {
        // Trim whitespace
        size_t start = cell.find_first_not_of(" \t");
        size_t end   = cell.find_last_not_of(" \t");
        if (start != std::string::npos)
            cells.push_back(cell.substr(start, end - start + 1));
        else
            cells.push_back("");
    }
    // Remove empty bookend entries from leading/trailing |
    if (!cells.empty() && cells.front().empty()) cells.erase(cells.begin());
    if (!cells.empty() && cells.back().empty())  cells.pop_back();
    return cells;
}

static int s_tableCounter = 0;

static void RenderMarkdownTable(const std::vector<std::string>& tableLines) {
    if (tableLines.size() < 2) return;

    auto headers = SplitTableRow(tableLines[0]);
    if (headers.empty()) return;

    int numCols = (int)headers.size();
    char tableId[32];
    snprintf(tableId, sizeof(tableId), "##mdtable_%d", s_tableCounter++);

    if (ImGui::BeginTable(tableId, numCols,
            ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        for (auto& h : headers)
            ImGui::TableSetupColumn(h.c_str());
        ImGui::TableHeadersRow();

        // Skip header (index 0) and separator (index 1)
        for (size_t r = 2; r < tableLines.size(); ++r) {
            auto cells = SplitTableRow(tableLines[r]);
            ImGui::TableNextRow();
            for (int c = 0; c < numCols; ++c) {
                ImGui::TableNextColumn();
                if (c < (int)cells.size())
                    ImGui::TextUnformatted(cells[c].c_str());
            }
        }
        ImGui::EndTable();
    }
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// Inline markdown renderer (bold, italic, inline code)
// ---------------------------------------------------------------------------

void RenderInlineMarkdown(const std::string& line, const ImVec4& defaultColor) {
    static const HighlightColors colors;
    const ImVec4 boldColor   = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
    const ImVec4 italicColor = ImVec4(0.75f, 0.80f, 0.90f, 1.0f);

    size_t i = 0;
    const size_t len = line.size();
    bool first = true;

    auto emitText = [&](const std::string& txt, const ImVec4& col) {
        if (txt.empty()) return;
        if (!first) ImGui::SameLine(0.0f, 0.0f);
        first = false;
        ImGui::TextColored(col, "%s", txt.c_str());
    };

    auto emitInlineCode = [&](const std::string& code) {
        if (!first) ImGui::SameLine(0.0f, 0.0f);
        first = false;

        ImVec2 pos = ImGui::GetCursorScreenPos();
        ImVec2 textSize = ImGui::CalcTextSize(code.c_str());
        float pad = 2.0f;

        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(
            ImVec2(pos.x - pad, pos.y - 1.0f),
            ImVec2(pos.x + textSize.x + pad, pos.y + textSize.y + 1.0f),
            ImGui::ColorConvertFloat4ToU32(colors.codeBg), 3.0f);

        ImGui::TextColored(colors.plain, "%s", code.c_str());
    };

    std::string accum;

    while (i < len) {
        // Inline code: `code`
        if (line[i] == '`') {
            emitText(accum, defaultColor);
            accum.clear();
            size_t end = line.find('`', i + 1);
            if (end != std::string::npos) {
                emitInlineCode(line.substr(i + 1, end - i - 1));
                i = end + 1;
                continue;
            }
        }

        // Bold: **text** or __text__
        if (i + 1 < len && ((line[i] == '*' && line[i+1] == '*') ||
                             (line[i] == '_' && line[i+1] == '_'))) {
            char marker = line[i];
            std::string closing(2, marker);
            size_t end = line.find(closing, i + 2);
            if (end != std::string::npos) {
                emitText(accum, defaultColor);
                accum.clear();
                emitText(line.substr(i + 2, end - i - 2), boldColor);
                i = end + 2;
                continue;
            }
        }

        // Italic: *text* or _text_ (single marker, not at word boundary for _)
        if ((line[i] == '*' || line[i] == '_') &&
            !(i + 1 < len && line[i+1] == line[i])) {
            char marker = line[i];
            size_t end = line.find(marker, i + 1);
            if (end != std::string::npos && end > i + 1) {
                emitText(accum, defaultColor);
                accum.clear();
                emitText(line.substr(i + 1, end - i - 1), italicColor);
                i = end + 1;
                continue;
            }
        }

        accum += line[i];
        ++i;
    }

    if (!accum.empty())
        emitText(accum, defaultColor);

    // If nothing was rendered at all (empty line), render empty text for spacing
    if (first)
        ImGui::TextUnformatted("");
}

// ---------------------------------------------------------------------------
// Block-level markdown renderer (headers, lists, rules, paragraphs)
// ---------------------------------------------------------------------------

static void RenderJustifiedParagraph(const std::string& text, const ImVec4& color)
{
    const float width = ImGui::GetContentRegionAvail().x;
    const float fontSize = ImGui::GetFontSize();
    const char* cursor = text.data();
    const char* end = cursor + text.size();
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    while (cursor < end)
    {
        const char* wrapEnd = ImGui::GetFont()->CalcWordWrapPosition(fontSize, cursor, end, width);
        if (wrapEnd == cursor)
        {
            ImGui::TextWrapped("%s", cursor);
            break;
        }

        const char* lineEnd = wrapEnd;
        while (lineEnd > cursor && lineEnd[-1] == ' ') --lineEnd;
        const auto spaces = std::count(cursor, lineEnd, ' ');
        const float lineWidth = ImGui::CalcTextSize(cursor, lineEnd).x;
        const float extra = spaces && wrapEnd < end ? (width - lineWidth) / spaces : 0.f;
        // Very short lines with few gaps are easier to read left-aligned.
        if (extra > 0.f && extra <= fontSize * 0.5f)
        {
            auto pos = ImGui::GetCursorScreenPos();
            auto* drawList = ImGui::GetWindowDrawList();
            const auto textColor = ImGui::GetColorU32(ImGuiCol_Text);
            for (const char* word = cursor; word < lineEnd;)
            {
                const char* space = std::find(word, lineEnd, ' ');
                drawList->AddText(pos, textColor, word, space);
                if (space == lineEnd) break;
                pos.x += ImGui::CalcTextSize(word, space + 1).x + extra;
                word = space + 1;
            }
            ImGui::Dummy(ImVec2(width, ImGui::GetTextLineHeight()));
        }
        else
        {
            ImGui::TextUnformatted(cursor, lineEnd);
        }

        cursor = wrapEnd;
        while (cursor < end && *cursor == ' ') ++cursor;
    }
    ImGui::PopStyleColor();
}

void RenderMarkdownBlock(const std::string& text, const ImVec4& defaultColor, bool justify) {
    // Reset table counter per render call for stable IDs
    s_tableCounter = 0;

    // Split into lines first so we can detect multi-line table blocks
    std::vector<std::string> lines;
    {
        std::istringstream stream(text);
        std::string l;
        while (std::getline(stream, l)) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(std::move(l));
        }
    }

    size_t i = 0;
    while (i < lines.size()) {
        const std::string& line = lines[i];

        // --- Detect markdown table blocks (consecutive | lines with a separator) ---
        if (IsTableLine(line) && i + 1 < lines.size() && IsTableSeparatorLine(lines[i + 1])) {
            std::vector<std::string> tableLines;
            tableLines.push_back(line);
            size_t j = i + 1;
            while (j < lines.size() && IsTableLine(lines[j])) {
                tableLines.push_back(lines[j]);
                ++j;
            }
            if (tableLines.size() >= 3) {
                RenderMarkdownTable(tableLines);
                i = j;
                continue;
            }
        }

        // --- Horizontal rule: --- or *** or ___ (3+ same char, nothing else) ---
        if (line.size() >= 3) {
            bool isRule = true;
            char rc = line[0];
            if (rc == '-' || rc == '*' || rc == '_') {
                for (char c : line) {
                    if (c != rc && !std::isspace(static_cast<unsigned char>(c))) {
                        isRule = false;
                        break;
                    }
                }
            } else {
                isRule = false;
            }
            if (isRule) {
                ImGui::Separator();
                ++i;
                continue;
            }
        }

        // --- Headers: # H1, ## H2, ### H3 ---
        if (!line.empty() && line[0] == '#') {
            int level = 0;
            while (level < (int)line.size() && line[level] == '#' && level < 3)
                ++level;
            if (level > 0 && level < (int)line.size() && line[level] == ' ') {
                std::string heading = line.substr(level + 1);
                float scale = (level == 1) ? 1.4f : (level == 2) ? 1.2f : 1.1f;
                ImGui::SetWindowFontScale(scale);
                RenderInlineMarkdown(heading, defaultColor);
                ImGui::SetWindowFontScale(1.0f);
                if (level <= 2)
                    ImGui::Separator();
                ++i;
                continue;
            }
        }

        // --- Bullet list: - item or * item (star followed by space) ---
        if (line.size() >= 2 &&
            ((line[0] == '-' && line[1] == ' ') ||
             (line[0] == '*' && line[1] == ' '))) {
            ImGui::Indent(12.0f);
            ImGui::TextColored(defaultColor, "%s", "\xe2\x80\xa2");  // bullet •
            ImGui::SameLine();
            RenderInlineMarkdown(line.substr(2), defaultColor);
            ImGui::Unindent(12.0f);
            ++i;
            continue;
        }

        // --- Numbered list: 1. item, 2. item, etc. ---
        {
            size_t dot = 0;
            while (dot < line.size() && std::isdigit(static_cast<unsigned char>(line[dot])))
                ++dot;
            if (dot > 0 && dot + 1 < line.size() && line[dot] == '.' && line[dot+1] == ' ') {
                ImGui::Indent(12.0f);
                std::string num = line.substr(0, dot + 1);
                ImGui::TextColored(defaultColor, "%s", num.c_str());
                ImGui::SameLine();
                RenderInlineMarkdown(line.substr(dot + 2), defaultColor);
                ImGui::Unindent(12.0f);
                ++i;
                continue;
            }
        }

        // --- Normal line ---
        if (justify && !line.empty())
        {
            std::string paragraph = line;
            for (std::string_view marker : {std::string_view{"**"}, std::string_view{"`"}})
            {
                auto open = paragraph.find(marker);
                while (open != std::string::npos)
                {
                    const auto close = paragraph.find(marker, open + marker.size());
                    if (close == std::string::npos) break;
                    paragraph.erase(close, marker.size());
                    paragraph.erase(open, marker.size());
                    open = paragraph.find(marker, close - marker.size());
                }
            }
            RenderJustifiedParagraph(paragraph, defaultColor);
        }
        else
            RenderInlineMarkdown(line, defaultColor);
        ++i;
    }
}

// ---------------------------------------------------------------------------
// Main render function
// ---------------------------------------------------------------------------

void RenderHighlightedText(const std::string& text, const ImVec4& defaultColor, bool justify) {
    if (text.empty()) return;

    static const HighlightColors colors;

    std::vector<TextSegment> segments = ParseSegments(text);

    for (const auto& seg : segments) {
        if (seg.kind == TextSegment::Kind::PlainText) {
            RenderMarkdownBlock(seg.content, defaultColor, justify);
            continue;
        }

        // --- Code block ---
        // Draw a subtle background behind the code block.
        ImVec2 contentRegionAvail = ImGui::GetContentRegionAvail();
        float padding = 6.0f;

        ImGui::Dummy(ImVec2(0.0f, 2.0f)); // small vertical spacer

        ImVec2 blockStartPos = ImGui::GetCursorScreenPos();

        // We will render all lines first into a group so ImGui can measure them,
        // then draw the background rectangle behind the group.
        // Use channel splitting so the background rect is drawn behind the text.
        ImDrawList* drawList = ImGui::GetWindowDrawList();
        drawList->ChannelsSplit(2);
        drawList->ChannelsSetCurrent(1); // text on top channel

        ImGui::BeginGroup();
        ImGui::Indent(padding);

        // Split code content into lines and tokenize each one.
        std::istringstream stream(seg.content);
        std::string line;
        bool inBlockComment = false;

        while (std::getline(stream, line)) {
            if (seg.lang == Language::None) {
                // Unknown language -- render as plain code text.
                ImGui::TextColored(colors.plain, "%s", line.c_str());
            } else {
                // Tokenize and render.
                std::vector<Token> tokens = TokenizeLine(line, seg.lang, inBlockComment);

                if (tokens.empty()) {
                    // Empty line -- just add a newline.
                    ImGui::TextUnformatted("");
                    continue;
                }

                bool first = true;
                for (const auto& tok : tokens) {
                    if (!first) {
                        ImGui::SameLine(0.0f, 0.0f);
                    }
                    first = false;

                    const ImVec4& col = ColorForToken(tok.kind, colors);
                    ImGui::TextColored(col, "%s", tok.text.c_str());
                }
            }
        }

        ImGui::Unindent(padding);
        ImGui::EndGroup();

        // Draw the background rectangle on the lower channel (behind text).
        ImVec2 blockEndPos = ImGui::GetItemRectMax();
        ImVec2 rectMin = ImVec2(blockStartPos.x, blockStartPos.y - 2.0f);
        ImVec2 rectMax = ImVec2(blockStartPos.x + contentRegionAvail.x, blockEndPos.y + 2.0f);

        drawList->ChannelsSetCurrent(0); // background channel
        ImU32 bgColor = ImGui::ColorConvertFloat4ToU32(colors.codeBg);
        drawList->AddRectFilled(rectMin, rectMax, bgColor, 4.0f);
        drawList->ChannelsMerge();

        ImGui::Dummy(ImVec2(0.0f, 2.0f)); // small vertical spacer after code block
    }
}

} // namespace eighty::ui

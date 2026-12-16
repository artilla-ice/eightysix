#pragma once

#include <string>
#include <vector>
#include <unordered_set>

#include "imgui.h"

namespace eighty::ui {

    // Supported languages for syntax highlighting.
    enum class Language {
        None,
        Java,
        TypeScript
    };

    // A single token produced by the highlighter's tokenizer.
    struct Token {
        enum class Kind {
            Keyword,
            TypeOrBuiltin,
            StringLiteral,
            Comment,
            Number,
            Plain
        };

        Kind        kind;
        std::string text;
    };

    // Color palette for syntax highlighting (IntelliJ Darcula-style on dark backgrounds).
    struct HighlightColors {
        ImVec4 keyword     = ImVec4(0.80f, 0.50f, 0.20f, 1.0f);   // orange (Darcula keywords)
        ImVec4 stringLit   = ImVec4(0.42f, 0.75f, 0.33f, 1.0f);   // green
        ImVec4 comment     = ImVec4(0.50f, 0.50f, 0.50f, 1.0f);   // gray
        ImVec4 number      = ImVec4(0.40f, 0.65f, 1.00f, 1.0f);   // blue
        ImVec4 typeBuiltin = ImVec4(0.65f, 0.80f, 0.65f, 1.0f);   // light green
        ImVec4 plain       = ImVec4(0.84f, 0.84f, 0.84f, 1.0f);   // light gray
        ImVec4 codeBg      = ImVec4(0.12f, 0.12f, 0.14f, 0.8f);   // dark bg
    };

    // Returns the color for a given token kind using the provided palette.
    const ImVec4& ColorForToken(Token::Kind kind, const HighlightColors& colors);

    // Detects the language from a code-fence tag (e.g. "java", "typescript", "ts").
    Language DetectLanguage(const std::string& tag);

    // Tokenizes a single line of source code for the given language.
    // |inBlockComment| is carried across lines for multi-line /* */ comments.
    std::vector<Token> TokenizeLine(const std::string& line, Language lang, bool& inBlockComment);

    // Renders a single line with inline markdown (bold, italic, inline code).
    void RenderInlineMarkdown(const std::string& line, const ImVec4& defaultColor);

    // Renders a block of plain text with markdown formatting (headers, lists, etc.).
    void RenderMarkdownBlock(const std::string& text, const ImVec4& defaultColor, bool justify = false);

    // Renders text that may contain ```code blocks``` with syntax highlighting.
    // Non-code text is rendered with ImGui::TextWrapped using the given color.
    void RenderHighlightedText(const std::string& text, const ImVec4& defaultColor, bool justify = false);

} // namespace eighty::ui

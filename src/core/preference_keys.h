#pragma once

// Centralized QSettings keys and defaults for persisted UI/preferences.
// Keeping them out of individual dialogs/widgets prevents one side from
// silently changing a key or default without the other following.
namespace PreferenceKey {
inline constexpr auto kDataLocation = "dataLocation";
inline constexpr auto kCustomDataLocation = "customDataLocation";
inline constexpr auto kFontQueue = "fontQueue";
inline constexpr auto kEnglishFontOverride = "englishFontOverride";
inline constexpr auto kFont = "font";
inline constexpr auto kFontSize = "fontSize";
inline constexpr auto kMarkdownPreviewFontOverride =
    "markdownPreviewFontOverride";
inline constexpr auto kMarkdownPreviewFontQueue =
    "markdownPreviewFontQueue";
inline constexpr auto kMarkdownPreviewEnglishFontOverride =
    "markdownPreviewEnglishFontOverride";
inline constexpr auto kMarkdownPreviewUseFontQueue =
    "markdownPreviewUseFontQueue";
inline constexpr auto kSourceFontOverride = "sourceFontOverride";
inline constexpr auto kSourceFontQueue = "sourceFontQueue";
inline constexpr auto kSourceCodeFontOverride = "sourceCodeFontOverride";
inline constexpr auto kSourceCodeFontQueue = "sourceCodeFontQueue";
inline constexpr auto kRecentFonts = "recentFonts";
inline constexpr auto kPdfExportOptions = "pdfExportOptions";
inline constexpr auto kCopyRichByDefault = "copyRichByDefault";
inline constexpr auto kPasteRichByDefault = "pasteRichByDefault";
inline constexpr auto kCopyPastedImages = "copyPastedImages";
inline constexpr auto kFitLargeImages = "fitLargeImages";
inline constexpr auto kUseFontQueue = "useFontQueue";
inline constexpr auto kFontColor = "fontColor";
inline constexpr auto kHighlightColor = "highlightColor";
inline constexpr auto kStyle = "style";
inline constexpr auto kCursorBlink = "cursorBlink";
inline constexpr auto kBlockCursor = "blockCursor";
inline constexpr auto kEditorMarginPreset = "editorMarginPreset";
inline constexpr auto kUndoLimit = "undoLimit";
inline constexpr auto kNavigation = "navigation";
inline constexpr auto kZoom = "zoom";
inline constexpr auto kToolbars = "toolbars";
inline constexpr auto kColumns = "columns";
inline constexpr auto kWindow = "window";
inline constexpr auto kToolbarPrefix = "bar/";
} // namespace PreferenceKey

namespace PreferenceDefault {
inline constexpr auto kDataLocation = "home";
inline constexpr auto kFontColor = "#ff0000";
inline constexpr auto kHighlightColor = "#ffff00";
inline constexpr auto kStyle = "Fusion";
inline constexpr bool kCopyRichByDefault = true;
inline constexpr bool kPasteRichByDefault = true;
inline constexpr bool kCopyPastedImages = true;
inline constexpr bool kFitLargeImages = true;
inline constexpr bool kCursorBlink = true;
inline constexpr bool kBlockCursor = false;
inline constexpr bool kNavigation = false;
inline constexpr bool kToolbarVisible = true;
inline constexpr double kFontSizeFallback = 11.0;
inline constexpr int kEditorMarginPreset = 0;
inline constexpr int kUndoLimit = 50;
inline constexpr int kZoom = 0;
inline constexpr int kRecentFontsLimit = 10;
} // namespace PreferenceDefault

#pragma once

#include <QString>

namespace LibreConnect {

enum class ExportCategory {
    Media,
    Slides,
    Study
};

/// Returns an organized export directory under <baseDir>/Exports/<Subfolder>
/// (Media, Slides, or Study). Creates the directory only when createIfMissing is true.
[[nodiscard]] QString resolveExportDirectory(const QString &archivePath,
                                             const QString &fallbackDir,
                                             ExportCategory category,
                                             bool createIfMissing = false);

/// Returns the subfolder name ("Media", "Slides", or "Study") for an export category.
[[nodiscard]] QString exportCategorySubfolder(ExportCategory category);

/// Opens the platform file manager with the given file highlighted/selected when supported:
/// - Windows: explorer.exe /select,<path>
/// - macOS: open -R <path>
/// - Linux: Freedesktop FileManager1 D-Bus ShowItems (Nautilus, Dolphin, Nemo, Thunar, Caja)
/// Falls back to opening the parent directory via QDesktopServices::openUrl().
bool revealInFileManager(const QString &filePath);

} // namespace LibreConnect

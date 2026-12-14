#pragma once

// Export Level: compresses chosen maps the way demo/tiled/rle_compress.py
// does and writes their include files.

#include "level_export.hpp"
#include "project.hpp"

#include <QDialog>

class QDialogButtonBox;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QSpinBox;

class ExportDialog final : public QDialog {
    Q_OBJECT

public:
    // current: the map to tick at first.
    ExportDialog(Project& project, const std::string& current, const std::filesystem::path& projectDir,
                 QWidget* parent = nullptr);

    // What was written, for the status bar; empty if nothing.
    QString written() const { return written_; }

private:
    void refresh();
    void exportNow();
    std::vector<int> chosen() const;
    QLineEdit* folderRow(const QString& title, const std::filesystem::path& value, QWidget* parent);

    Project& project_;
    std::filesystem::path projectDir_;
    std::vector<LevelExport> results_;   // per map, by index
    QString written_;

    QListWidget* maps_ = nullptr;
    QLineEdit* dir_ = nullptr;
    QLineEdit* spawnDir_ = nullptr;
    QSpinBox* capacity_ = nullptr;
    QPlainTextEdit* report_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};

#pragma once

// Metatile Layouts: view, create, duplicate, rename and delete the project's
// layouts, and pick one to open in the metatile editor.

#include "project.hpp"

#include <QDialog>

#include <string>
#include <utility>
#include <vector>

class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTimer;

class MetatileLayoutsDialog final : public QDialog {
    Q_OBJECT

public:
    MetatileLayoutsDialog(const Project& project, const ChrBlob& blob, QWidget* parent = nullptr);

    const std::vector<MetatileLayout>& layouts() const { return project_.layouts; }
    // Old name -> new name for every layout that came in and was renamed.
    std::vector<std::pair<std::string, std::string>> renames() const;
    // Layout to open in the editor, if "Open in Editor" closed the dialog; else empty.
    const std::string& openRequested() const { return open_; }

private:
    void select(int index);
    void addLayout(MetatileLayout layout);
    void removeSelected();
    void refresh();
    void refreshPreview();
    void tick();
    std::string unusedName() const;
    QString problem() const;

    Project project_;                      // a copy: layouts edited here, the rest for rendering
    const ChrBlob& blob_;
    std::vector<std::string> originals_;   // name each came in with; empty for new ones
    int selected_ = -1;
    std::string open_;
    long vblank_ = 0;
    WindowOffsets shown_{};

    QListWidget* list_ = nullptr;
    QPushButton* duplicate_ = nullptr;
    QPushButton* remove_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLabel* info_ = nullptr;
    QLabel* preview_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* openButton_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};

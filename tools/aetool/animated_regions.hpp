#pragma once

// Animated Regions editor: name each animated series of graphics, draw it on
// the blob, set how many bytes make one frame, and watch the selected one play.

#include "project.hpp"

#include <QDialog>
#include <QImage>

#include <vector>

class BlobMap;
class QCheckBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTimer;

class AnimatedRegionsDialog final : public QDialog {
    Q_OBJECT

public:
    AnimatedRegionsDialog(const std::vector<AnimatedRegion>& initial, const ChrBlob& blob,
                          QWidget* parent = nullptr);

    const std::vector<AnimatedRegion>& regions() const { return regions_; }
    // Old name -> new name for every region that came in and was renamed.
    std::vector<std::pair<std::string, std::string>> renames() const;

private:
    void select(int index);
    void addRegion(int lma, int size);
    void removeSelected();
    void editSelected();
    void refresh();
    void tick();
    void showFrame();
    std::string unusedName() const;
    QString duplicateName() const;

    std::vector<AnimatedRegion> regions_;
    std::vector<std::string> originals_;   // name each came in with; empty for new ones
    int selected_ = -1;
    QImage tiles_;     // whole blob, from renderBlobTiles()
    int blobBytes_;

    int frame_ = 0;
    int ticks_ = 0;

    BlobMap* map_ = nullptr;
    QListWidget* list_ = nullptr;
    QPushButton* remove_ = nullptr;
    QLineEdit* name_ = nullptr;
    QSpinBox* lma_ = nullptr;
    QSpinBox* size_ = nullptr;
    QSpinBox* frameSize_ = nullptr;
    QLabel* frames_ = nullptr;
    QLabel* preview_ = nullptr;
    QLabel* frameInfo_ = nullptr;
    QLabel* problem_ = nullptr;
    QCheckBox* play_ = nullptr;
    QSpinBox* rate_ = nullptr;
    QTimer* timer_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};

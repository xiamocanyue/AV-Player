#pragma once
#include <QLabel>
#include <QPushButton>
#include <QWidget>
#include <memory>

namespace AV {
class OpenGLView;
struct Player;
} // namespace AV

class PlayerWidget final : public QWidget {
    Q_OBJECT
public:
    explicit PlayerWidget(QWidget *parent, std::shared_ptr<AV::Player> player);
    ~PlayerWidget() override;

    AV::OpenGLView *openGLView() const { return open_gl_view_; }

private:
    AV::OpenGLView *open_gl_view_{nullptr};
    std::shared_ptr<AV::Player> player_ptr_;
};

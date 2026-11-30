#include "PlayerWidget.h"

#include <QVBoxLayout>

#include "OpenGLView.h"
#include "Player.h"

PlayerWidget::PlayerWidget(QWidget *parent, std::shared_ptr<AV::Player> player) : QWidget(parent), player_ptr_(player) {
    open_gl_view_ = new AV::OpenGLView(this);
    if (player_ptr_)
        player_ptr_->AttachDisplayView(open_gl_view_->GetVideoDisplayView());

    auto *vbox = new QVBoxLayout(this);
    vbox->setContentsMargins(0, 0, 0, 0);
    vbox->addWidget(open_gl_view_);
}

PlayerWidget::~PlayerWidget() {
    if (player_ptr_ && open_gl_view_)
        player_ptr_->DetachDisplayView(open_gl_view_->GetVideoDisplayView());
}
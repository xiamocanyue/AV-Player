#include "OpenGLView.h"

#include "Interface/VideoDisplay.h"

namespace AV {

OpenGLView::OpenGLView(QWidget *parent) : QOpenGLWidget(parent) {
    video_display_ = std::shared_ptr<VideoDisplay>(VideoDisplay::Create());
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void OpenGLView::initializeGL() {
    if (video_display_)
        video_display_->InitializeGL();
}

void OpenGLView::resizeGL(int w, int h) {
    gl_width_ = w * devicePixelRatio();
    gl_height_ = h * devicePixelRatio();
}

void OpenGLView::paintGL() {
    if (video_display_) {
        video_display_->Render(gl_width_, gl_height_, 0.0, 0.0, 0.0);
    }
    update();
}

}; // namespace AV
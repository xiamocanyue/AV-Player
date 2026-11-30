#pragma once

#ifdef _WIN32
#include <glad/glad.h>
#endif
#include <QOpenGLContext>
#include <QOpenGLWidget>
#include <memory>

namespace AV {

struct VideoDisplay;

class OpenGLView : public QOpenGLWidget {
    Q_OBJECT

public:
    explicit OpenGLView(QWidget *parent = nullptr);
    ~OpenGLView() override = default;

    std::shared_ptr<VideoDisplay> GetVideoDisplayView() { return video_display_; }

protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;

private:
    int gl_width_{0};
    int gl_height_{0};
    std::shared_ptr<VideoDisplay> video_display_;
};

}; // namespace AV

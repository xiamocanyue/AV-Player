#pragma once 

#include <memory>

#ifdef _WIN32
#include <glad/glad.h>
#endif
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QThread>

namespace AV {

class GLContext {
public:
    explicit GLContext(void* sharedGLContext);
    virtual ~GLContext();

    bool Initialize();
    void Destroy();
    void MakeCurrent();
    void DoneCurrent();
    void* GetSharedGLContext() { return shared_gl_ctx_; }

private:
    void CreateOnGUIThread(bool* created);

    QOpenGLContext* shared_gl_ctx_{nullptr};
    // 每个线程需要独立的 QOpenGLContext/QOffscreenSurface，否则 Qt 拒绝
    // 跨线程 makeCurrent ("Cannot make QOpenGLContext current in a different thread")。
    // 用 thread_local 保证各线程拿到自己的 context。
    QOpenGLContext*& tlsContext();
    QOffscreenSurface*& tlsSurface();
};


};
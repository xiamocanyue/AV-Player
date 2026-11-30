#pragma once

#ifdef _WIN32
#include <glad/glad.h>
#else
#include <QOpenGLFunctions>
#endif

#include <cstddef>
#include <memory>
#include <mutex>
#include <vector>

namespace AV {

class TaskPool;

enum class GLTextureConsumer {
    kDisplay,
    kEncoder,
};

/**
 * 池化的 OpenGL 纹理槽，封装跨共享上下文的双向 GLsync 同步：
 * - write_fence：Producer（VideoPipeline）渲染完成并 glFlush 后写入，Consumer（VideoDisplay / VideoEncoder）采样前 glWaitSync。
 * - display_read_fence / encoder_read_fence：Consumer 绘制/读取完成后写入，Producer 复用该槽位前 glWaitSync，防止 Write-After-Read 撕裂。
 */
struct GLTextureSlot {
    unsigned int texture_id{0};
    int width{0};
    int height{0};

    /// Producer GL 线程调用：创建 write_fence 并 glFlush()（替代 glFinish() 硬同步）
    void MarkWriteComplete();

    /// Consumer GL 线程调用：在绑定/采样 texture_id 前插入 GPU 侧等待（不阻塞 CPU）
    void WaitWriteFence();

    /// Consumer GL 线程调用：绘制/读取命令提交后记录/刷新读完成 Fence（覆盖旧值防止暂停重绘堆积）
    void MarkReadComplete(GLTextureConsumer consumer);

    /// Producer GL 线程调用：复用纹理前在 GPU 侧等待所有消费者读完成并清理读/写 Fence
    void WaitAndClearFences();

    /// 必须在持有有效 GL 上下文的线程调用：销毁纹理与所有残留 Fence
    void DestroyGLResources();

private:
    std::mutex fence_mutex_;
    GLsync write_fence_{nullptr};
    GLsync display_read_fence_{nullptr};
    GLsync encoder_read_fence_{nullptr};
};

/**
 * OpenGL 纹理复用池：
 * - 消除每帧 glGenTextures / glDeleteTextures 开销
 * - VideoFrameData 析构时仅将槽位归还空闲队列（无任何 GL 调用），彻底避免跨线程无 GL 上下文析构隐患
 * - 管线停止后若仍有外部在途帧，通过 fallback TaskPool（常驻 GL 上下文）安全回收
 */
class GLTexturePool {
public:
    explicit GLTexturePool(std::weak_ptr<TaskPool> fallbackTaskPool = {}, size_t maxPoolSize = 8);
    ~GLTexturePool();

    void SetFallbackTaskPool(std::weak_ptr<TaskPool> fallbackTaskPool);

    /// 仅在 Producer（VideoPipeline）GL 线程调用：获取或创建匹配尺寸的复用纹理槽
    std::shared_ptr<GLTextureSlot> Acquire(int width, int height);

    /// 仅在 Producer（VideoPipeline）GL 线程退出前调用：销毁池中所有空闲纹理与 Fence
    void DestroyAllOnGLThread();

private:
    struct State {
        std::mutex pool_mutex;
        std::vector<GLTextureSlot*> free_slots;
        bool destroyed{false};
        size_t max_pool_size{8};
        std::weak_ptr<TaskPool> fallback_task_pool;
    };

    static void RecycleSlot(const std::shared_ptr<State>& state, GLTextureSlot* slot);

    std::shared_ptr<State> state_;
};

}  // namespace AV

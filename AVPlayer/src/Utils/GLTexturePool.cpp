#include "Utils/GLTexturePool.h"

#include "Core/TaskPool.h"

namespace AV {

void GLTextureSlot::MarkWriteComplete() {
    GLsync newFence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();

    GLsync oldFence = nullptr;
    {
        std::lock_guard<std::mutex> lock(fence_mutex_);
        oldFence = write_fence_;
        write_fence_ = newFence;
    }
    if (oldFence) {
        glDeleteSync(oldFence);
    }
}

void GLTextureSlot::WaitWriteFence() {
    GLsync fence = nullptr;
    {
        std::lock_guard<std::mutex> lock(fence_mutex_);
        fence = write_fence_;
    }
    if (fence) {
        glWaitSync(fence, 0, GL_TIMEOUT_IGNORED);
    }
}

void GLTextureSlot::MarkReadComplete(GLTextureConsumer consumer) {
    GLsync newFence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glFlush();

    GLsync oldFence = nullptr;
    {
        std::lock_guard<std::mutex> lock(fence_mutex_);
        if (consumer == GLTextureConsumer::kDisplay) {
            oldFence = display_read_fence_;
            display_read_fence_ = newFence;
        } else {
            oldFence = encoder_read_fence_;
            encoder_read_fence_ = newFence;
        }
    }
    if (oldFence) {
        glDeleteSync(oldFence);
    }
}

void GLTextureSlot::WaitAndClearFences() {
    GLsync writeFence = nullptr;
    GLsync displayFence = nullptr;
    GLsync encoderFence = nullptr;
    {
        std::lock_guard<std::mutex> lock(fence_mutex_);
        writeFence = write_fence_;
        write_fence_ = nullptr;
        displayFence = display_read_fence_;
        display_read_fence_ = nullptr;
        encoderFence = encoder_read_fence_;
        encoder_read_fence_ = nullptr;
    }
    if (writeFence) {
        glDeleteSync(writeFence);
    }
    if (displayFence) {
        glWaitSync(displayFence, 0, GL_TIMEOUT_IGNORED);
        glDeleteSync(displayFence);
    }
    if (encoderFence) {
        glWaitSync(encoderFence, 0, GL_TIMEOUT_IGNORED);
        glDeleteSync(encoderFence);
    }
}

void GLTextureSlot::DestroyGLResources() {
    GLsync wf = nullptr;
    GLsync df = nullptr;
    GLsync ef = nullptr;
    {
        std::lock_guard<std::mutex> lock(fence_mutex_);
        wf = write_fence_;
        write_fence_ = nullptr;
        df = display_read_fence_;
        display_read_fence_ = nullptr;
        ef = encoder_read_fence_;
        encoder_read_fence_ = nullptr;
    }
    if (wf) glDeleteSync(wf);
    if (df) glDeleteSync(df);
    if (ef) glDeleteSync(ef);

    if (texture_id != 0) {
        glDeleteTextures(1, &texture_id);
        texture_id = 0;
    }
    width = 0;
    height = 0;
}

GLTexturePool::GLTexturePool(std::weak_ptr<TaskPool> fallbackTaskPool, size_t maxPoolSize)
    : state_(std::make_shared<State>()) {
    state_->fallback_task_pool = std::move(fallbackTaskPool);
    state_->max_pool_size = maxPoolSize > 0 ? maxPoolSize : 8;
}

GLTexturePool::~GLTexturePool() {
    // 兜底标记销毁（正常流程应在 GL 线程提前调用 DestroyAllOnGLThread()）
    std::lock_guard<std::mutex> lock(state_->pool_mutex);
    state_->destroyed = true;
}

void GLTexturePool::SetFallbackTaskPool(std::weak_ptr<TaskPool> fallbackTaskPool) {
    std::lock_guard<std::mutex> lock(state_->pool_mutex);
    state_->fallback_task_pool = std::move(fallbackTaskPool);
}

std::shared_ptr<GLTextureSlot> GLTexturePool::Acquire(int width, int height) {
    GLTextureSlot* slot = nullptr;
    {
        std::lock_guard<std::mutex> lock(state_->pool_mutex);
        if (!state_->free_slots.empty()) {
            slot = state_->free_slots.back();
            state_->free_slots.pop_back();
        }
    }

    if (!slot) {
        slot = new GLTextureSlot();
    } else {
        // 复用前先在 GPU 侧等待上一次消费者读完成，并清理旧的写 Fence
        slot->WaitAndClearFences();
    }

    if (slot->texture_id == 0) {
        glGenTextures(1, &slot->texture_id);
        glBindTexture(GL_TEXTURE_2D, slot->texture_id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);
        slot->width = width;
        slot->height = height;
    } else if (slot->width != width || slot->height != height) {
        glBindTexture(GL_TEXTURE_2D, slot->texture_id);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glBindTexture(GL_TEXTURE_2D, 0);
        slot->width = width;
        slot->height = height;
    }

    std::shared_ptr<State> state = state_;
    return std::shared_ptr<GLTextureSlot>(slot, [state](GLTextureSlot* s) {
        RecycleSlot(state, s);
    });
}

void GLTexturePool::RecycleSlot(const std::shared_ptr<State>& state, GLTextureSlot* slot) {
    if (!slot) return;

    std::shared_ptr<TaskPool> fallback;
    {
        std::lock_guard<std::mutex> lock(state->pool_mutex);
        if (!state->destroyed && state->free_slots.size() < state->max_pool_size) {
            state->free_slots.push_back(slot);
            return;
        }
        fallback = state->fallback_task_pool.lock();
    }

    // 池已销毁或超过上限：投递到持有常驻 GL 上下文的 TaskPool 安全释放纹理与 Fence
    if (fallback) {
        fallback->SubmitTask([slot]() {
            slot->DestroyGLResources();
            delete slot;
        });
    } else {
        delete slot;
    }
}

void GLTexturePool::DestroyAllOnGLThread() {
    std::vector<GLTextureSlot*> slotsToDestroy;
    {
        std::lock_guard<std::mutex> lock(state_->pool_mutex);
        state_->destroyed = true;
        slotsToDestroy.swap(state_->free_slots);
    }

    for (GLTextureSlot* slot : slotsToDestroy) {
        slot->DestroyGLResources();
        delete slot;
    }
}

}  // namespace AV

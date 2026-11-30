#pragma once

enum AVFrameFlag {
    kKeyFrame = 1 << 0,
    kFlush = 1 << 1,
    kEOS = 1 << 2,
};
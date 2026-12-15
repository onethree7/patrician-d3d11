#pragma once

namespace sgl {
// Sets the frame rate pace_frame() holds. Call from the thread that paces, before its next frame.
void set_frame_pace(unsigned fps) noexcept;
// Waits until one frame period after the previous frame. A frame that is already late returns at once and starts a new
// schedule, so the limit is never exceeded to catch up.
void __cdecl pace_frame() noexcept;
}

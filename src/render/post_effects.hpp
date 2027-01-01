#pragma once

#include <cstdint>

namespace ss {

/// Full-screen extras between the world and the HUD: motion blur, saturation, blur behind menus.
/// Costs nothing while all of them are off.
class PostEffects {
public:
    PostEffects() = default;
    ~PostEffects() { destroy(); }
    PostEffects(const PostEffects&) = delete;
    PostEffects& operator=(const PostEffects&) = delete;

    struct Params {
        float motion_blur = 0.0f;  // share of the previous picture that stays, for a 60 FPS frame
        float saturation = 1.0f;   // 1 when the world already has it
        float menu_blur = 0.0f;    // 0..1
        float dt = 0.016f;
    };
    void run(uint32_t fbo, uint32_t w, uint32_t h, const Params& p);
    void destroy();

private:
    bool resize(uint32_t w, uint32_t h);

    uint32_t prog_ = 0, trail_prog_ = 0, vao_ = 0;
    uint32_t scene_ = 0, scene_fbo_ = 0, history_ = 0, history_fbo_ = 0;
    uint32_t w_ = 0, h_ = 0;
    int32_t u_params_ = -1, u_texel_ = -1;
    bool failed_ = false, history_valid_ = false;
};

}  // namespace ss

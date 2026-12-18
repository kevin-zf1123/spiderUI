#include "internal.hpp"
#include <jni.h>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace spiderui {
namespace {
// The native event pump does not return to Java between labels. Bound local
// references explicitly, including on failed allocations and Java exceptions.
struct LocalFrame {
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());

    LocalFrame() {
        if (!env)
            throw std::runtime_error("Android JVM unavailable");
        check(env->PushLocalFrame(16) == 0);
    }
    ~LocalFrame() { env->PopLocalFrame(nullptr); }
    void check(bool ok = true) const {
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            ok = false;
        }
        if (!ok)
            throw std::runtime_error("Cannot rasterize Android text");
    }
    jbyteArray bytes(std::string_view value) const {
        if (value.size() > std::size_t(std::numeric_limits<jsize>::max()))
            throw std::length_error("Text dimensions");
        auto out = env->NewByteArray(jsize(value.size()));
        check(out);
        if (!value.empty()) {
            env->SetByteArrayRegion(out, 0, jsize(value.size()), reinterpret_cast<const jbyte*>(value.data()));
            check();
        }
        return out;
    }
};
} // namespace

Picture rasterize_text(std::string_view text, float px, std::string_view family) {
    if (!(px > 0 && px <= 4096))
        throw std::length_error("Text dimensions");
    LocalFrame frame;
    auto env = frame.env;
    // FindClass alone uses the bootstrap loader on a native worker thread.
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    frame.check(activity);
    auto host = env->GetObjectClass(activity);
    frame.check(host);
    auto get_loader = env->GetMethodID(host, "getClassLoader", "()Ljava/lang/ClassLoader;");
    frame.check(get_loader);
    auto loader = env->CallObjectMethod(activity, get_loader);
    frame.check(loader);
    auto loader_class = env->GetObjectClass(loader);
    frame.check(loader_class);
    auto load = env->GetMethodID(loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    frame.check(load);
    auto name = env->NewStringUTF("org.spiderui.TextRenderer");
    frame.check(name);
    auto renderer = static_cast<jclass>(env->CallObjectMethod(loader, load, name));
    frame.check(renderer);
    auto draw = env->GetStaticMethodID(renderer, "rasterize", "([BF[B)[I");
    frame.check(draw);
    auto pixels = static_cast<jintArray>(
        env->CallStaticObjectMethod(renderer, draw, frame.bytes(text), px, frame.bytes(family)));
    frame.check(pixels);
    const auto count = env->GetArrayLength(pixels);
    frame.check(count >= 2);
    jint dims[2];
    env->GetIntArrayRegion(pixels, 0, 2, dims);
    frame.check(dims[0] > 0 && dims[1] > 0 && std::int64_t(dims[0]) * dims[1] == count - 2);
    auto image = std::make_shared<Image>(dims[0], dims[1]);
    std::vector<jint> row(dims[0]);
    std::size_t index = 0;
    for (int y = 0; y < dims[1]; ++y) {
        env->GetIntArrayRegion(pixels, 2 + y * dims[0], dims[0], row.data());
        frame.check();
        for (auto argb : row) {
            image->rgba[index++] = 255;
            image->rgba[index++] = 255;
            image->rgba[index++] = 255;
            image->rgba[index++] = std::uint32_t(argb) >> 24;
        }
    }
    return image;
}
} // namespace spiderui

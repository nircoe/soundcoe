#include <soundcoe/core/audio_context.hpp>
#include <soundcoe/core/error_handler.hpp>
#include <core/al_call.hpp>
#include <core/logger.hpp>
#include <algorithm>
#include <climits>
#include <utility>

namespace soundcoe
{
    namespace internal
    {
        audio_context::audio_context(ALCdevice *device) : m_device(device) { }

        audio_context::~audio_context()
        {
            if (!m_device) return;

            if (m_context)
            {
                const auto current = alc_current_context("Get Context Before Destroy");
                if (!current)
                    get_logger().warning("audio_context::~audio_context: Failed to get the current context: " +
                                         current.error().message);
                else if (*current == m_context)
                {
                    if (auto r = alc_call(m_device, "Make Context Current NULL", alcMakeContextCurrent, nullptr); !r)
                        get_logger().warning("audio_context::~audio_context: Failed to release the context: " +
                                             r.error().message);
                }

                if (auto r = alc_call(m_device, "Destroy Context", alcDestroyContext, m_context); !r)
                    get_logger().warning("audio_context::~audio_context: Failed to destroy the context: " +
                                         r.error().message);
            }

            if (auto r = alc_call(m_device, "Close Device", alcCloseDevice, m_device); !r)
                get_logger().warning("audio_context::~audio_context: Failed to close the device: " + r.error().message);
        }

        audio_context::audio_context(audio_context &&other) noexcept
            : m_device(std::exchange(other.m_device, nullptr)), m_context(std::exchange(other.m_context, nullptr))
        {
        }

        std::expected<audio_context, error> audio_context::create(std::size_t max_sources,
                                                                  const std::string &device_name)
        {
            const auto current = alc_current_context("Get Current Context");
            if (!current) return std::unexpected(current.error());
            if (*current)
                return std::unexpected(error_handler::make_error(
                    error_code::invalid_state, "audio_context::create: A context is already current"));

            get_logger().debug("audio_context::create: Opening ALCdevice: " +
                               (device_name.empty() ? "default" : device_name));
            auto device = alc_call(nullptr, "Open Audio Device", alcOpenDevice,
                                   device_name.empty() ? nullptr : device_name.c_str());
            if (!device) return std::unexpected(device.error());
            audio_context result(*device);

            const ALCint attributes[] = {ALC_MONO_SOURCES,
                                         static_cast<ALCint>(std::min<std::size_t>(max_sources, INT_MAX)), 0};
            auto context =
                alc_call(result.m_device, "Create Audio Context", alcCreateContext, result.m_device, attributes);
            if (!context) return std::unexpected(context.error());
            result.m_context = *context;

            if (auto r = alc_call(result.m_device, "Make Context Current", alcMakeContextCurrent, result.m_context); !r)
                return std::unexpected(r.error());

            get_logger().info("audio_context::create: audio_context created successfully");
            return result;
        }

        ALCdevice *audio_context::get_device() const
        {
            return m_device;
        }

        ALCcontext *audio_context::get_context() const
        {
            return m_context;
        }
    } // namespace internal
} // namespace soundcoe

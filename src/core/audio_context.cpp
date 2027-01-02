#include <soundcoe/core/audio_context.hpp>
#include <core/al_call.hpp>
#include <core/logger.hpp>

namespace soundcoe
{
    namespace internal
    {
        audio_context::audio_context() { }

        audio_context::~audio_context()
        {
            if (auto r = shutdown(); !r)
                get_logger().warning("audio_context::~audio_context: Failed to shut down: " + r.error().message);
        }

        std::expected<void, error> audio_context::initialize(const std::string &device_name)
        {
            bool device_opened = false, context_created = false;
            if (m_initialized)
            {
                const auto current = alc_current_context("Get Current Context");
                if (m_device && m_context)
                {
                    if (current && *current == m_context)
                    {
                        get_logger().info("audio_context::initialize: audio_context is already initialized");
                        return {};
                    }
                    device_opened = true;
                    context_created = true;
                }
                else if (m_device && !m_context)
                {
                    device_opened = true;
                    context_created = false;
                }
            }

            if (!device_opened)
            {
                get_logger().debug("audio_context::initialize: Initializing ALCdevice: " +
                                   (device_name.empty() ? "default" : device_name));
                auto device = alc_call(nullptr, "Open Audio Device", alcOpenDevice,
                                       device_name.empty() ? nullptr : device_name.c_str());
                if (!device) return std::unexpected(device.error());
                m_device = *device;
            }

            if (!context_created)
            {
                get_logger().info("audio_context::initialize: Initializing audio_context");
                auto context = alc_call(m_device, "Create Audio Context", alcCreateContext, m_device, nullptr);
                if (!context)
                {
                    if (auto r = alc_call(m_device, "Close Device After Context Failure", alcCloseDevice, m_device); !r)
                        get_logger().warning("audio_context::initialize: Failed to close the device: " +
                                             r.error().message);
                    m_device = nullptr;
                    return std::unexpected(context.error());
                }
                m_context = *context;
            }

            get_logger().debug("audio_context::initialize: Make audio_context current");
            if (auto current = alc_call(m_device, "Make Context Current", alcMakeContextCurrent, m_context); !current)
            {
                if (auto r =
                        alc_call(m_device, "Destroy Context After Activation Failure", alcDestroyContext, m_context);
                    !r)
                    get_logger().warning("audio_context::initialize: Failed to destroy the context: " +
                                         r.error().message);
                if (auto r = alc_call(m_device, "Close Device After Activation Failure", alcCloseDevice, m_device); !r)
                    get_logger().warning("audio_context::initialize: Failed to close the device: " + r.error().message);
                m_device = nullptr;
                m_context = nullptr;
                m_initialized = false;
                return std::unexpected(current.error());
            }

            m_initialized = true;
            get_logger().info("audio_context::initialize: audio_context initialized successfully");
            return {};
        }

        std::expected<void, error> audio_context::shutdown()
        {
            if (!m_initialized) return {};

            get_logger().info("audio_context::shutdown: Shutting down audio_context");

            std::expected<void, error> result;

            if (auto r = alc_call(m_device, "Make Context Current NULL", alcMakeContextCurrent, nullptr); !r)
                result = std::unexpected(r.error());
            else
                get_logger().debug("audio_context::shutdown: Make Context Current NULL succeed");

            if (m_context)
            {
                if (auto r = alc_call(m_device, "Destroy Context", alcDestroyContext, m_context); !r)
                {
                    if (result) result = std::unexpected(r.error());
                }
                else
                    get_logger().debug("audio_context::shutdown: Destroy Context succeed");
            }
            m_context = nullptr;

            if (m_device)
            {
                if (auto r = alc_call(m_device, "Close Device", alcCloseDevice, m_device); !r)
                {
                    if (result) result = std::unexpected(r.error());
                }
                else
                    get_logger().debug("audio_context::shutdown: Close Device succeed");
            }
            m_device = nullptr;
            m_initialized = false;

            if (result) get_logger().info("audio_context::shutdown: audio_context shutdown complete successfully");
            return result;
        }

        bool audio_context::is_initialized() const
        {
            return m_initialized;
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

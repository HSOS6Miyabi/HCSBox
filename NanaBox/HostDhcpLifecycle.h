#pragma once
#include <filesystem>
#include <memory>
namespace NanaBox::HostNatDhcp
{
    // RuntimeService only: machine authorization is read from protected HKLM,
    // never from a caller-provided binding, interface, or settings object.
    class Lifecycle
    {
        struct Impl;
        std::unique_ptr<Impl> m_impl;
    public:
        Lifecycle(std::filesystem::path const& protectedRoot, void* serviceStopping);
        ~Lifecycle();
        Lifecycle(Lifecycle const&) = delete;
        Lifecycle& operator=(Lifecycle const&) = delete;
    };
}

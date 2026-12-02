#include "Plan9Client.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using namespace NanaBox::P9;
    using Client = NanaBox::P9::Client;

    enum class FidKind
    {
        Extension,
        Data,
        Control
    };

    struct FidState
    {
        FidKind Kind = FidKind::Data;
        std::vector<std::string> Path;
    };

    Bytes frame(std::uint8_t type, std::uint16_t tag, Writer const& body)
    {
        Writer result;
        result.U32(static_cast<std::uint32_t>(body.Data.size() + 7))
            .U8(type)
            .U16(tag)
            .Raw(body.Data.data(), body.Data.size());
        return std::move(result.Data);
    }

    void qid(Writer& writer, std::uint8_t type, std::uint64_t path)
    {
        writer.U8(type).U32(0).U64(path);
    }

    Bytes error(std::uint16_t tag, std::uint32_t number)
    {
        return frame(7, tag, Writer().U32(number));
    }

    class Server
    {
        std::map<std::uint32_t, FidState> Fids;
        std::uint64_t NextQid = 1;

        Bytes walk(Reader& request)
        {
            auto source = request.U32();
            auto target = request.U32();
            auto count = request.U16();
            std::vector<std::string> names;
            names.reserve(count);
            for (unsigned i = 0; i < count; ++i)
                names.push_back(request.String());
            request.End();

            auto found = Fids.find(source);
            if (found == Fids.end())
                return {};
            auto state = found->second;
            Writer body;
            body.U16(count);
            for (auto const& name : names)
            {
                if (state.Kind == FidKind::Extension)
                {
                    if (name == "root")
                        state = FidState{FidKind::Data, {}};
                    else if (name == "control")
                        state = FidState{FidKind::Control, {}};
                    else
                        return {};
                }
                else if (state.Kind == FidKind::Data)
                {
                    state.Path.push_back(name);
                }
                else
                {
                    return {};
                }
                qid(body, state.Kind == FidKind::Control ? 0 : 0x80, NextQid++);
            }
            Fids[target] = std::move(state);
            return std::move(body.Data);
        }

    public:
        bool AtomicSupported = true;
        std::uint32_t UnsupportedErrno = 2;
        bool InvalidCapability = false;
        bool FailClear = false;
        std::uint32_t RenameErrno = 0;
        unsigned ExtensionAttachCount = 0;
        unsigned LegacyAttachCount = 0;
        std::vector<Bytes> ControlWrites;
        std::vector<std::pair<std::string, std::string>> Renames;

        Bytes exchange(Bytes const& input, std::uint32_t)
        {
            Reader header(input);
            auto size = header.U32();
            auto type = header.U8();
            auto tag = header.U16();
            if (size != input.size())
                throw ProtocolError("fixture received a malformed request frame");
            Reader request(header.Raw(header.Remaining()));
            Writer body;

            switch (type)
            {
            case 100:
            {
                auto messageSize = request.U32();
                auto protocol = request.String();
                request.End();
                if (protocol != "9P2000.L")
                    return error(tag, 95);
                body.U32(messageSize).String(protocol);
                return frame(101, tag, body);
            }
            case 104:
            {
                auto fid = request.U32();
                (void)request.U32();
                (void)request.String();
                auto attachName = request.String();
                (void)request.U32();
                request.End();
                if (attachName == "nanabox-atomic-v1")
                {
                    ++ExtensionAttachCount;
                    if (!AtomicSupported)
                        return error(tag, UnsupportedErrno);
                    Fids[fid] = FidState{FidKind::Extension, {}};
                }
                else if (attachName == "root")
                {
                    ++LegacyAttachCount;
                    Fids[fid] = FidState{FidKind::Data, {}};
                }
                else
                {
                    return error(tag, 2);
                }
                qid(body, 0x80, NextQid++);
                return frame(105, tag, body);
            }
            case 110:
            {
                auto response = walk(request);
                if (response.empty())
                {
                    return error(tag, 9);
                }
                return frame(111, tag, Writer().Raw(response.data(), response.size()));
            }
            case 12:
            {
                auto fid = request.U32();
                (void)request.U32();
                request.End();
                auto found = Fids.find(fid);
                if (found == Fids.end())
                    return error(tag, 9);
                qid(body, found->second.Kind == FidKind::Control ? 0 : 0x80, NextQid++);
                body.U32(found->second.Kind == FidKind::Control ? 65536 : 0);
                return frame(13, tag, body);
            }
            case 116:
            {
                auto fid = request.U32();
                auto offset = request.U64();
                auto count = request.U32();
                request.End();
                auto found = Fids.find(fid);
                if (found == Fids.end() || found->second.Kind != FidKind::Control)
                    return error(tag, 9);
                std::string capability("NBRNAM01\x01\x00\x00\x00\x01\x00\x00\x00", 16);
                if (InvalidCapability)
                    capability[12] = 0;
                auto actual = offset >= capability.size()
                    ? 0u
                    : static_cast<std::uint32_t>(std::min<std::uint64_t>(count, capability.size() - offset));
                body.U32(actual);
                if (actual)
                    body.Raw(capability.data() + offset, actual);
                return frame(117, tag, body);
            }
            case 118:
            {
                auto fid = request.U32();
                auto offset = request.U64();
                auto count = request.U32();
                auto bytes = request.Raw(count);
                request.End();
                auto found = Fids.find(fid);
                if (found == Fids.end() || found->second.Kind != FidKind::Control || offset != 0)
                    return error(tag, 9);
                ControlWrites.push_back(bytes);
                if (FailClear && bytes.size() == 12 &&
                    bytes[0] == 'N' && bytes[1] == 'B' && bytes[2] == 'R' && bytes[3] == 'N' &&
                    bytes[4] == 'A' && bytes[5] == 'M' && bytes[6] == '0' && bytes[7] == '1' &&
                    bytes[8] == 2)
                    return error(tag, 5);
                body.U32(count);
                return frame(119, tag, body);
            }
            case 74:
            {
                (void)request.U32();
                auto oldName = request.String();
                (void)request.U32();
                auto newName = request.String();
                request.End();
                Renames.emplace_back(std::move(oldName), std::move(newName));
                if (RenameErrno)
                    return error(tag, RenameErrno);
                return frame(75, tag, body);
            }
            case 120:
            {
                auto fid = request.U32();
                request.End();
                Fids.erase(fid);
                return frame(121, tag, body);
            }
            default:
                return error(tag, 95);
            }
        }
    };

    template <typename Action>
    void expectRemote(Action&& action, std::uint32_t expected)
    {
        try
        {
            action();
        }
        catch (RemoteError const& error)
        {
            assert(error.Number == expected);
            return;
        }
        assert(false && "expected a remote error");
    }

    template <typename Action>
    void expectProtocolError(Action&& action)
    {
        try
        {
            action();
        }
        catch (ProtocolError const&)
        {
            return;
        }
        assert(false && "expected a protocol error");
    }

    Bytes controlFrame(std::uint32_t op, std::string const& oldParent,
        std::string const& oldLeaf, std::string const& newParent, std::string const& newLeaf)
    {
        Writer writer;
        writer.Raw("NBRNAM01", 8).U32(op).String(oldParent).String(oldLeaf).String(newParent).String(newLeaf);
        return std::move(writer.Data);
    }

    Bytes clearFrame()
    {
        Writer writer;
        writer.Raw("NBRNAM01", 8).U32(2);
        return std::move(writer.Data);
    }

    std::string longParent(unsigned components248)
    {
        std::string result;
        for (unsigned i = 0; i < 128; ++i)
        {
            result.push_back('/');
            result.append(i < components248 ? 248 : 247, 'a');
        }
        return result;
    }

    void supportedClientWritesArmRenameClear()
    {
        Server server;
        Client client([&](Bytes const& request, std::uint32_t size) { return server.exchange(request, size); });
        client.Connect("root", true);
        assert(client.SupportsAtomicRename());
        client.RenameNoReplace("/src/item", "/dst/item");
        assert(server.ExtensionAttachCount == 1 && server.LegacyAttachCount == 0);
        assert(server.ControlWrites.size() == 2);
        auto expectedArm = controlFrame(1, "/src", "item", "/dst", "item");
        assert(server.ControlWrites[0] == expectedArm);
        assert(server.ControlWrites[1] == clearFrame());
        assert(server.ControlWrites[1].size() == 12);
        assert(server.Renames.size() == 1);
        assert(server.Renames[0] == std::make_pair(std::string("item"), std::string("item")));
    }

    void oldServerFallsBackWithoutClaimingSupport(std::uint32_t unsupportedErrno)
    {
        Server server;
        server.AtomicSupported = false;
        server.UnsupportedErrno = unsupportedErrno;
        Client client([&](Bytes const& request, std::uint32_t size) { return server.exchange(request, size); });
        client.Connect("root", true);
        assert(!client.SupportsAtomicRename());
        assert(server.ExtensionAttachCount == 1 && server.LegacyAttachCount == 1);
        expectRemote([&] { client.RenameNoReplace("/src/item", "/dst/item"); }, 95);
        assert(server.ControlWrites.empty() && server.Renames.empty());
    }

    void renameFailureStillClears()
    {
        Server server;
        server.RenameErrno = 2;
        Client client([&](Bytes const& request, std::uint32_t size) { return server.exchange(request, size); });
        client.Connect("root", true);
        expectRemote([&] { client.RenameNoReplace("/src/item", "/dst/item"); }, 2);
        assert(server.ControlWrites.size() == 2);
        assert(server.ControlWrites[0] == controlFrame(1, "/src", "item", "/dst", "item"));
        assert(server.ControlWrites[1] == clearFrame());
        assert(server.Renames.size() == 1);
    }

    void clearFailurePoisonsClient()
    {
        Server server;
        server.FailClear = true;
        Client client([&](Bytes const& request, std::uint32_t size) { return server.exchange(request, size); });
        client.Connect("root", true);
        expectProtocolError([&] { client.RenameNoReplace("/src/item", "/dst/item"); });
        auto callsBefore = server.ControlWrites.size();
        assert(callsBefore == 2);
        expectProtocolError([&] { (void)client.Walk("/src"); });
        assert(server.ControlWrites.size() == callsBefore);
        assert(server.Renames.size() == 1);
    }

    void capabilityAndFrameBoundsAreChecked()
    {
        {
            Server server;
            server.InvalidCapability = true;
            Client client([&](Bytes const& request, std::uint32_t size) { return server.exchange(request, size); });
            expectProtocolError([&] { client.Connect("root", true); });
        }
        {
            Server server;
            Client client([&](Bytes const& request, std::uint32_t size) { return server.exchange(request, size); });
            client.Connect("root", true);
            auto parentAtLimit = longParent(3);
            assert(parentAtLimit.size() == 31747);
            auto leafAtLimit = std::string(1011, 'x');
            client.RenameNoReplace(parentAtLimit + "/" + leafAtLimit,
                parentAtLimit + "/" + leafAtLimit);
            assert(server.ControlWrites.size() == 2);
            assert(server.ControlWrites[0].size() == 65536);

            server.ControlWrites.clear();
            auto oversizedTarget = std::string(1012, 'y');
            expectRemote([&] {
                client.RenameNoReplace(parentAtLimit + "/" + leafAtLimit,
                    parentAtLimit + "/" + oversizedTarget);
            }, 36);
            assert(server.ControlWrites.empty());
            assert(server.Renames.size() == 1);
        }
    }
}

int main()
{
    supportedClientWritesArmRenameClear();
    oldServerFallsBackWithoutClaimingSupport(2);
    oldServerFallsBackWithoutClaimingSupport(95);
    renameFailureStillClears();
    clearFailurePoisonsClient();
    capabilityAndFrameBoundsAreChecked();
}

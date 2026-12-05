#pragma once

#include <Spore/IO/StreamMemory.h>

#include <array>
#include <charconv>
#include <climits>
#include <cstring>
#include <string_view>

namespace
{
    constexpr std::string_view opacityXmlOpen = "<CreaturePartOpacity version=\"1\">"; // Change the version when the serialized layout changes
    constexpr std::string_view opacityXmlClose = "</CreaturePartOpacity>";
    constexpr std::string_view modelXmlClose = "</sporemodel>";
    constexpr std::string_view xmlWhitespace = " \t\r\n";

    // Stop at 4 mib (not mb) even when the decoded png stream cannot report its size
    constexpr size_t maxOpacityXmlSize = 4 * 1024 * 1024;
    constexpr std::string_view binaryXmlSignature = "CPOX";
    constexpr size_t binaryXmlTrailerSize = sizeof(uint32_t) + binaryXmlSignature.size();

    bool HasCreationXmlType(uint32_t type)
    {
        return type == TypeIDs::crt || type == TypeIDs::bld || type == TypeIDs::vcl || type == TypeIDs::ufo;
    }

    std::string ReadOpacityXmlText(IO::IStream& stream, int start)
    {
        const auto end = stream.GetSize();
        const int position = stream.GetPosition();

        // Keep the native reader's position when probing for opacity
        if (position < 0 || start < 0 || end <= static_cast<size_t>(start) ||
            end - start > maxOpacityXmlSize || !stream.SetPosition(start))
            return {};
        std::string xml(end - start, '\0');
        const auto read = stream.Read(xml.data(), xml.size());
        stream.SetPosition(position);
        return read == static_cast<int>(xml.size()) ? std::move(xml) : std::string{};
    }

    std::string ReadDecodedOpacityXml(IO::IStream& stream)
    {
        // DecodePNG returns a decompression stream that cannot report a reliable size or rewind
        std::string xml;
        std::array<char, 4096> buffer;
        for (;;)
        {
            const int read = stream.Read(buffer.data(), buffer.size());
            if (read < 0 || static_cast<size_t>(read) > buffer.size() || xml.size() + read > maxOpacityXmlSize)
                return {};
            if (read == 0)
                return xml;
            xml.append(buffer.data(), read);
        }
    }

    std::vector<uint8_t> DecodeOpacityElement(std::string_view element, size_t count)
    {
        // Ensure the element has the correct opening and closing tags for the opacity XML format
        if (element.size() < opacityXmlOpen.size() + opacityXmlClose.size() ||
            element.substr(0, opacityXmlOpen.size()) != opacityXmlOpen ||
            element.substr(element.size() - opacityXmlClose.size()) != opacityXmlClose)
            return {};

        auto values = element.substr(opacityXmlOpen.size(),
            element.size() - opacityXmlOpen.size() - opacityXmlClose.size());
        std::vector<uint8_t> levels;

        // Torso first, then one value per saved block
        levels.reserve(count);
        auto next = values.find_first_not_of(xmlWhitespace);
        while (next != std::string_view::npos)
        {
            values.remove_prefix(next);
            const auto token = values.substr(0, values.find_first_of(xmlWhitespace));
            int level = 0;
            const auto parsed = std::from_chars(token.data(), token.data() + token.size(), level);

            // Reject partial numbers and extra values so opacity stays aligned with the saved parts
            // Each opacity value must also be in the range from zero to full opacity
            if (parsed.ec != std::errc{} || parsed.ptr != token.data() + token.size() ||
                level < 0 || level > fullOpacity || levels.size() == count)
                return {};

            levels.push_back(static_cast<uint8_t>(level)); // Store the validated opacity level
            values.remove_prefix(token.size());
            next = values.find_first_not_of(xmlWhitespace);
        }
        return levels.size() == count ? std::move(levels) : std::vector<uint8_t>{};
    }

    std::vector<uint8_t> DecodeOpacityXml(std::string_view xml, size_t count)
    {
        // The writer places the element last inside sporemodel so it can be found from the end
        const auto start = xml.rfind(opacityXmlOpen);
        const auto rootEnd = xml.rfind(modelXmlClose);

        if (start == xml.npos || rootEnd == xml.npos || start >= rootEnd)
            return {};

        auto element = xml.substr(start, rootEnd - start);
        element = element.substr(0, element.find_last_not_of(xmlWhitespace) + 1);
        return DecodeOpacityElement(element, count);
    }

    std::string MakeOpacityElement(const std::vector<uint8_t>& levels)
    {
        std::string xml(opacityXmlOpen);
        for (size_t i = 0; i < levels.size(); ++i)
        {
            if (i)
                xml += ' ';
            xml += std::to_string(levels[i]);
        }
        xml += opacityXmlClose;
        return xml;
    }

    std::vector<uint8_t> ReadBinaryOpacityXml(IO::IStream& stream, size_t count)
    {
        const int position = stream.GetPosition();
        const auto end = stream.GetSize();
        if (position < 0 || end > INT_MAX || end < binaryXmlTrailerSize ||
            !stream.SetPosition(static_cast<int>(end - binaryXmlTrailerSize)))
            return {};

        std::array<char, binaryXmlTrailerSize> trailer;
        const int read = stream.Read(trailer.data(), trailer.size());
        stream.SetPosition(position);
        uint32_t length = 0;

        // Read the length from the trailer at the end of the stream
        // The signature distinguishes an opacity trailer from the end of an ordinary binary save
        if (read != static_cast<int>(trailer.size()) ||
            std::string_view(trailer.data() + sizeof(length), binaryXmlSignature.size()) != binaryXmlSignature)
            return {};

        std::memcpy(&length, trailer.data(), sizeof(length));
        const auto payloadEnd = end - binaryXmlTrailerSize;

        // The length points back from the trailer to the start of the xml payload
        // Reject an invalid length before seeking outside the payload
        if (!length || length > maxOpacityXmlSize || length > payloadEnd ||
            !stream.SetPosition(static_cast<int>(payloadEnd - length)))
            return {};

        std::string element(length, '\0');
        const int payloadRead = stream.Read(element.data(), element.size());
        stream.SetPosition(position);
        return payloadRead == static_cast<int>(length) ? DecodeOpacityElement(element, count) : std::vector<uint8_t>{};
    }

    bool WriteBinaryOpacityXml(IO::IStream& stream, const std::vector<uint8_t>& levels)
    {
        // The trailer points back to the XML so we can skip the binary payload
        auto data = MakeOpacityElement(levels);
        if (data.size() > maxOpacityXmlSize)
            return false;
        const auto length = static_cast<uint32_t>(data.size());
        data.append(reinterpret_cast<const char*>(&length), sizeof(length));
        data += binaryXmlSignature;
        return static_cast<uint8_t>(stream.Write(data.data(), data.size())) != 0;
    }
}

#pragma once

#include <juce_core/juce_core.h>

namespace RoomInvite
{
    inline constexpr char scheme[] = "sonoroom://join/";
    inline constexpr char parameterBase[] = "sonoroom://join";
    inline constexpr auto server = "your-server.example";
    inline constexpr char codeCharacters[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";

    inline juce::String parseCode(juce::String text)
    {
        text = text.trim().unquoted();
        if (text.startsWithIgnoreCase(scheme))
            text = text.substring(sizeof(scheme) - 1);

        if (text.isEmpty() || text.length() > 32
            || !text.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-")
            || text.startsWithChar('-') || text.endsWithChar('-'))
            return {};

        return text.toUpperCase();
    }

    inline juce::String createCode()
    {
        juce::String code;
        auto& random = juce::Random::getSystemRandom();
        for (int i = 0; i < 8; ++i)
            code += juce::juce_wchar(codeCharacters[random.nextInt(sizeof(codeCharacters) - 1)]);
        return code;
    }

    inline juce::String link(const juce::String& code)
    {
        return scheme + code;
    }

    inline juce::String shareableParameterLink(const juce::URL& url)
    {
        return url.toString(true).replace(")", "%29");
    }

    inline juce::String parameterLink(const juce::String& host, int port, const juce::String& room,
                                      const juce::String& password, bool isPublic)
    {
        auto url = juce::URL(parameterBase).withParameter("s", host + ":" + juce::String(port))
                                           .withParameter("g", room);
        if (password.isNotEmpty())
            url = url.withParameter("p", password);
        if (isPublic)
            url = url.withParameter("public", "1");
        return shareableParameterLink(url);
    }

    inline bool isParameterLink(const juce::URL& url)
    {
        const auto base = url.toString(false);
        auto group = url.getParameterNames().indexOf("g", true);
        return url.isWellFormed() && group >= 0 && url.getParameterValues()[group].isNotEmpty()
            && (base.equalsIgnoreCase(parameterBase) || url.getScheme() == "sonobus"
                || base == "http://go.sonobus.net/sblaunch"
                || base == "https://go.sonobus.net/sblaunch");
    }

    inline juce::String extractLink(const juce::String& text)
    {
        const auto closers = juce::String::fromUTF8("\"')]}>\xe2\x80\x9d\xe2\x80\x99"
                                                   "\xe3\x80\x8d\xe3\x80\x8f\xef\xbc\x89");
        for (const auto& token : juce::StringArray::fromTokens(text, " \t\r\n", "")) {
            int first = token.length();
            juce::String link;
            for (const auto* prefix : { scheme, parameterBase, "sonobus://", "https://", "http://" }) {
                for (int pos = token.indexOfIgnoreCase(prefix); pos >= 0 && pos < first;
                     pos = token.indexOfIgnoreCase(pos + 1, prefix)) {
                    const auto candidate = token.substring(pos).trimCharactersAtEnd(closers);
                    if ((candidate.startsWithIgnoreCase(scheme) && parseCode(candidate).isNotEmpty())
                        || isParameterLink(juce::URL(candidate))) {
                        first = pos;
                        link = candidate;
                        break;
                    }
                }
            }
            if (link.isNotEmpty())
                return link;
        }
        return {};
    }
}

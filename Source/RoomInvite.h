#pragma once

#include <juce_core/juce_core.h>
#include "RoomServerAddress.h"

namespace RoomInvite
{
    inline constexpr char scheme[] = "sonoroom://join/";
    inline constexpr char parameterBase[] = "sonoroom://join";
    inline constexpr char shareableCodePrefix[] = "room:";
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

    struct ShortInvite
    {
        juce::String code;
        RoomServerAddress::Address server;
    };

    inline ShortInvite parseShortInvite(juce::String text)
    {
        text = text.trim().unquoted();
        if (text.startsWithIgnoreCase(shareableCodePrefix))
            text = text.substring(sizeof(shareableCodePrefix) - 1);
        else if (!text.startsWithIgnoreCase(scheme))
            return { parseCode(text), {} };

        const auto separator = text.indexOfChar('@');
        if (separator < 0)
            return { parseCode(text), {} };

        const auto code = parseCode(text.substring(0, separator));
        const auto serverText = text.substring(separator + 1);
        const auto server = RoomServerAddress::parse(serverText);
        if (code.isEmpty() || !server || serverText.containsAnyOf(" \t\r\n"))
            return {};
        return { code, server };
    }

    inline juce::String shareableCode(const juce::String& code, const RoomServerAddress::Address& server)
    {
        return server ? shareableCodePrefix + code + "@" + server.toString() : code;
    }

    inline juce::String link(const juce::String& code, const RoomServerAddress::Address& server = {})
    {
        return server ? scheme + code + "@" + server.toString() : scheme + code;
    }

    inline juce::String parameterLink(const juce::String& room, const juce::String& password, bool isPublic,
                                      const RoomServerAddress::Address& server = {})
    {
        auto url = juce::URL(parameterBase).withParameter("g", room);
        if (password.isNotEmpty())
            url = url.withParameter("p", password);
        if (isPublic)
            url = url.withParameter("public", "1");
        if (server)
            url = url.withParameter("server", server.toString());
        return url.toString(true);
    }

    struct ParameterInvite {
        juce::String groupName;
        juce::String groupPassword;
        bool groupIsPublic = false;
        RoomServerAddress::Address server;
    };

    struct RoomShareState {
        bool shortInvite = false;
        bool hasPassword = false;
        bool isPublic = false;
        juce::String shareableCode;
        juce::String linkWithPassword;
        juce::String linkWithoutPassword;
    };

    inline RoomShareState buildRoomShareState(const juce::String& groupName, const juce::String& password,
                                              bool isPublic, const RoomServerAddress::Address& server = {})
    {
        RoomShareState state;
        if (groupName.isEmpty())
            return state;

        state.isPublic = isPublic;
        const auto code = parseCode(groupName);
        state.shortInvite = code.isNotEmpty() && code == groupName && !isPublic && password.isEmpty();
        if (state.shortInvite) {
            state.shareableCode = shareableCode(code, server);
            state.linkWithPassword = link(code, server);
            state.linkWithoutPassword = state.linkWithPassword;
            return state;
        }

        state.hasPassword = password.isNotEmpty();
        state.linkWithPassword = parameterLink(groupName, password, isPublic, server);
        state.linkWithoutPassword =
            state.hasPassword ? parameterLink(groupName, {}, isPublic, server) : state.linkWithPassword;
        return state;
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

    inline bool parseParameterLink(const juce::URL& url, ParameterInvite& out)
    {
        if (!isParameterLink(url))
            return false;

        const auto& pnames = url.getParameterNames();
        const auto& pvals = url.getParameterValues();

        RoomServerAddress::Address server;
        if (url.toString(false).equalsIgnoreCase(parameterBase)) {
            const auto index = pnames.indexOf("server", true);
            if (index >= 0 && !(server = RoomServerAddress::parse(pvals[index])))
                return false;
        }
        out.server = server;

        int ind = pnames.indexOf("g", true);
        if (ind >= 0) {
            out.groupName = pvals[ind];
            if ((ind = pnames.indexOf("p", true)) >= 0)
                out.groupPassword = pvals[ind];
            else
                out.groupPassword.clear();

            if ((ind = pnames.indexOf("public", true)) >= 0)
                out.groupIsPublic = pvals[ind].getIntValue() > 0;
            else
                out.groupIsPublic = false;
        }

        return true;
    }

    inline juce::String extractLink(const juce::String& text)
    {
        constexpr juce::juce_wchar wrappers[][2] = {
            { '"', '"' }, { '\'', '\'' }, { '(', ')' }, { '[', ']' }, { '{', '}' }, { '<', '>' },
            { U'\u201c', U'\u201d' }, { U'\u2018', U'\u2019' },
            { U'\u300c', U'\u300d' }, { U'\u300e', U'\u300f' }, { U'\uff08', U'\uff09' }
        };
        for (const auto& token : juce::StringArray::fromTokens(text, " \t\r\n", "")) {
            const int length = token.length();
            int first = length;
            juce::String link;
            for (const auto* prefix : { scheme, parameterBase, "sonobus://", "https://", "http://" }) {
                for (int pos = token.indexOfIgnoreCase(prefix); pos >= 0 && pos < first;
                     pos = token.indexOfIgnoreCase(pos + 1, prefix)) {
                    int end = length;
                    juce::String expectedSuffix;
                    for (int opener = pos - 1; opener >= 0; --opener) {
                        bool found = false;
                        for (const auto& wrapper : wrappers) {
                            if (token[opener] == wrapper[0]) {
                                expectedSuffix += wrapper[1];
                                found = true;
                                break;
                            }
                        }
                        if (!found)
                            break;
                        if (token.endsWith(expectedSuffix))
                            end = length - expectedSuffix.length();
                    }
                    const auto candidate = token.substring(pos, end);
                    if ((candidate.startsWithIgnoreCase(scheme) && parseShortInvite(candidate).code.isNotEmpty())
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

    inline juce::String clipboardInvite(const juce::String& text, bool explicitPaste)
    {
        const auto link = extractLink(text);
        if (!explicitPaste)
            return link.startsWithIgnoreCase("sonoroom://") ? link : juce::String();

        if (link.isNotEmpty())
            return link;
        return parseShortInvite(text).server ? text : juce::String();
    }

    inline bool shouldOpenClipboardInvite(const juce::File& preference, const juce::String& fingerprint)
    {
        if (preference.loadFileAsString() == fingerprint)
            return false;

        if (preference.getParentDirectory().createDirectory())
            preference.replaceWithText(fingerprint);
        return true;
    }
}

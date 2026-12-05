// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Character-class checks for identifiers read from files, packages and archives.
// These replace std::regex patterns with counted repeats such as [0-9a-f]{64}:
// libstdc++ compiles each repeat into that many copies of the atom and recurses
// once per copy, which overflowed the stack of LTO-optimized MinGW builds.

#include <cstddef>
#include <string_view>

namespace GAGCore::TextShape
{
	constexpr bool lowerHexDigit(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }
	constexpr bool asciiDigit(char c) { return c >= '0' && c <= '9'; }
	constexpr bool asciiLower(char c) { return c >= 'a' && c <= 'z'; }
	constexpr bool asciiAlnum(char c) { return asciiDigit(c) || asciiLower(c) || (c >= 'A' && c <= 'Z'); }

	// Every character satisfies the predicate (true for an empty view).
	template <typename Predicate>
	constexpr bool all(std::string_view text, Predicate predicate)
	{
		for (char c : text)
			if (!predicate(c))
				return false;
		return true;
	}

	// Win32 recognizes DOS devices by their case-insensitive basename even
	// when a path supplies an extension.
	constexpr bool windowsDeviceComponent(std::string_view component)
	{
		auto stem = component.substr(0, component.find('.'));
		while (!stem.empty() && stem.back() == ' ')
			stem.remove_suffix(1);
		const auto equals = [](std::string_view text, std::string_view upper)
		{
			if (text.size() != upper.size())
				return false;
			for (std::size_t i = 0; i < text.size(); ++i)
			{
				const char ch = asciiLower(text[i]) ? char(text[i] - ('a' - 'A')) : text[i];
				if (ch != upper[i])
					return false;
			}
			return true;
		};
		if (equals(stem, "CON") || equals(stem, "PRN") || equals(stem, "AUX") ||
			equals(stem, "NUL") || equals(stem, "CONIN$") || equals(stem, "CONOUT$"))
			return true;
		const auto prefix = stem.substr(0, 3);
		if (!equals(prefix, "COM") && !equals(prefix, "LPT"))
			return false;
		const auto digit = stem.substr(3);
		return (digit.size() == 1 && digit.front() >= '1' && digit.front() <= '9') ||
			digit == "\xc2\xb9" || digit == "\xc2\xb2" || digit == "\xc2\xb3";
	}

	// Exactly `length` characters of [0-9a-f].
	constexpr bool lowerHex(std::string_view text, std::size_t length)
	{
		return text.size() == length && all(text, lowerHexDigit);
	}

	// A lowercase UUID: [0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}.
	constexpr bool lowerUuid(std::string_view text)
	{
		if (text.size() != 36)
			return false;
		for (std::size_t i = 0; i < text.size(); ++i)
		{
			const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
			if (dash ? text[i] != '-' : !lowerHexDigit(text[i]))
				return false;
		}
		return true;
	}
}

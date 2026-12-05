// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <BinaryStream.h>

#include <array>
#include <cstring>
#include <cmath>
#include <stdexcept>
#include <string>
#include <SDL3/SDL_endian.h>

namespace GAGCore
{
	namespace
	{
		using ScalarBytes = std::array<Uint8, 8>;

		void checkScalarSize(size_t size)
		{
			if (size != 2 && size != 4 && size != 8)
				throw std::ios_base::failure("Invalid binary scalar width");
		}

		template <class Word, class Convert>
		void convertWord(Uint8* bytes, Convert convert)
		{
			Word word;
			std::memcpy(&word, bytes, sizeof(word));
			word = convert(word);
			std::memcpy(bytes, &word, sizeof(word));
		}
	}

	void BinaryOutputStream::write(const void *data, const size_t size, std::string_view name)
	{
		if(doingSHA1)
			SHA1Update(&sha1Context, (const Uint8*)data, size);
		backend->write(data, size);
	}
	
	void BinaryOutputStream::writeEndianIndependent(const void *v, const size_t size, std::string_view name)
	{
		checkScalarSize(size);
		ScalarBytes bytes;
		std::memcpy(bytes.data(), v, size);
		if (size == 2)
			convertWord<Uint16>(bytes.data(), [](Uint16 word) { return SDL_Swap16BE(word); });
		else
		{
			// Eight-byte scalars historically encode two words in storage order.
			for (size_t offset = 0; offset < size; offset += sizeof(Uint32))
				convertWord<Uint32>(bytes.data() + offset, [](Uint32 word) { return SDL_Swap32BE(word); });
		}
		if (doingSHA1)
			SHA1Update(&sha1Context, bytes.data(), size);
		backend->write(bytes.data(), size);
	}

	// Same bytes and hash as writeUint16 per value: sections are not stored.
	void BinaryOutputStream::writeUint16Sections(const Uint16 *values, size_t count, std::string_view name)
	{
		Uint8 bytes[16384];
		while (count > 0)
		{
			const size_t chunk = count < sizeof(bytes) / 2 ? count : sizeof(bytes) / 2;
			for (size_t i = 0; i < chunk; ++i)
			{
				bytes[2*i] = static_cast<Uint8>(values[i] >> 8);
				bytes[2*i+1] = static_cast<Uint8>(values[i]);
			}
			if(doingSHA1)
				SHA1Update(&sha1Context, bytes, chunk * 2);
			backend->write(bytes, chunk * 2);
			values += chunk;
			count -= chunk;
		}
	}
	
	void BinaryOutputStream::writeText(const std::string &v, std::string_view name)
	{
		writeUint32(v.size(), "");
		write(v.c_str(), v.size(), "");
	}
	
	void BinaryOutputStream::enableSHA1()
	{
		doingSHA1=true;
		SHA1Init(&sha1Context);
	}
	
	
	void BinaryOutputStream::finishSHA1(Uint8 sha1[20])
	{
		doingSHA1=false;
		SHA1Final(sha1, &sha1Context);
	}
	
	void BinaryInputStream::validateUntrusted()
	{
		untrusted = true;
		checkedReads = true;
	}

	void BinaryInputStream::checkUint32(const std::string& name, Uint32 value) const
	{
		// The field name is supplied by the reader. Binary files do not store
		// names; the check is on the value the engine is about to trust.
		if (name == "implementitionID" && value > MaxSavedAIImplementation)
			throw std::ios_base::failure("Saved AI implementation is not a known controller");
		if ((name == "areasCount" || name == "flagsCount") && value > 65536u)
			throw std::ios_base::failure("Oversized saved collection: " + name);
	}

	void BinaryInputStream::checkReal(const std::string& name, double value) const
	{
		if (!std::isfinite(value))
			throw std::ios_base::failure("Non-finite saved number: " + name);
	}

	void BinaryInputStream::checkText(const std::string& name, const std::string& value) const
	{
		const bool script = name == "script" || name == "sourceCode";
		const bool aiConfig = name == "values";
		// SGSL compiles with c_str(), so a NUL hides the rest of the source from
		// the parser while the saved program counter still addresses that parse.
		// USL and JavaScript keep the bytes after the NUL. Reject the split.
		if ((script || aiConfig) && value.find('\0') != std::string::npos)
			throw std::ios_base::failure("Saved script contains an embedded NUL");
	}

	void BinaryInputStream::read(void *data, size_t size, const std::string name)
	{
		if (size == 0) return;
		if (checkedReads || untrusted)
		{
			if (!backend->readExact(data, size))
				throw std::ios_base::failure("Incomplete binary field: " + name);
		}
		else
			backend->read(data, size);
	}

	void BinaryInputStream::readEndianIndependent(void *v, size_t size, const std::string name)
	{
		checkScalarSize(size);
		ScalarBytes bytes{};
		read(bytes.data(), size, name);
		if (size == 2)
			convertWord<Uint16>(bytes.data(), [](Uint16 word) { return SDL_Swap16BE(word); });
		else
		{
			for (size_t offset = 0; offset < size; offset += sizeof(Uint32))
				convertWord<Uint32>(bytes.data() + offset, [](Uint32 word) { return SDL_Swap32BE(word); });
		}
		std::memcpy(v, bytes.data(), size);
	}
	
	// Upper bound on any string written by writeText. Beyond this the bits on
	// the wire are taken to be garbage rather than a real string. Mirrors the
	// 1 MiB cap used by NetSendOrder::decodeData (see MAX_NET_SEND_ORDER_SIZE).
	constexpr size_t MAX_BINARY_STRING_LENGTH = 1024 * 1024;

	std::string BinaryInputStream::readText(const std::string name)
	{
		size_t len = readUint32("");

		// We don't use strings longer than MAX_BINARY_STRING_LENGTH, so beyond that the bits don't represent a string.
		if (len > MAX_BINARY_STRING_LENGTH)
		{
			// TODO: Make a BadFileFormatException (or similar) class and if necessary update the catch'es at
			//  - ChooseMapScreen.cpp : 167
			//  - Engine.cpp : 218, 688, 754, 932
			//  - MapEdit.cpp : 1135
			throw std::ios_base::failure("String "+name+" length > "+std::to_string(MAX_BINARY_STRING_LENGTH));
		}

		// Length-prefixed fields can contain zero bytes (for example password hashes).
		std::string value(len, '\0');
		read(value.data(), value.size(), name);
		if (untrusted)
			checkText(name, value);
		return value;
	}
}

// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#include <BinaryStream.h>

#include <cmath>
#include <stdexcept>
#include <string>
#include <valarray>
#include <assert.h>
// For htons/htonl
#ifdef WIN32
	#include <windows.h>
#else
	#include <netinet/in.h>
#endif

namespace GAGCore
{
	void BinaryOutputStream::write(const void *data, const size_t size, std::string_view name)
	{
		if(doingSHA1)
			SHA1Update(&sha1Context, (const Uint8*)data, size);
		backend->write(data, size);
	}
	
	void BinaryOutputStream::writeEndianIndependent(const void *v, const size_t size, std::string_view name)
	{
		if (size==2)
		{
			*(Uint16 *)v = htons(*(Uint16 *)v);
		}
		else if (size==4)
		{
			*(Uint32 *)v = htonl(*(Uint32 *)v);
		}
		else if (size==8)
		{
			*(Uint32 *)v = htonl(*(Uint32 *)v);
			*((Uint32 *)v+1) = htonl(*((Uint32 *)v+1));
		}
		else
			assert(false);
		if(doingSHA1)
			SHA1Update(&sha1Context, (const Uint8*)v, size);
		backend->write(v, size);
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
		if (script && value.size() > 256u * 1024u)
			throw std::ios_base::failure("Saved script is too large");
		if (aiConfig && value.size() > 262144u)
			throw std::ios_base::failure("Saved AI configuration is too large");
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
		read(v, size, name);
		if (size==2)
		{
			*(Uint16 *)v = ntohs(*(Uint16 *)v);
		}
		else if (size==4)
		{
			*(Uint32 *)v = ntohl(*(Uint32 *)v);
		}
		else if (size==8)
		{
			*(Uint32 *)v = ntohl(*(Uint32 *)v);
			*((Uint32 *)v+1) = ntohl(*((Uint32 *)v+1));
		}
		else
			assert(false);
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

		std::valarray<char> buffer(len+1);
		read(&buffer[0], len, "");
		buffer[len] = 0;

		// Length-prefixed fields can contain zero bytes (for example password hashes).
		std::string text(&buffer[0], len);
		if (untrusted)
			checkText(name, text);
		return text;
	}
}

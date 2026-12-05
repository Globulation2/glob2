// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2001-2004 Stephane Magnenat & Luc-Olivier de Charrière

#pragma once

#include <Stream.h>
#include <StreamBackend.h>
#include "Sha1.h"

namespace GAGCore
{
	/// This class compresses data in a binary format.
	/// The name argument in most functions isn't used, and the writeEnterSection has no effect.
	/// Only the order in which you write the data to the stream is important.
	class BinaryOutputStream : public OutputStream
	{
	protected:
		StreamBackend *backend;
		SHA1_CTX sha1Context;
		bool doingSHA1;
	public:
		BinaryOutputStream(StreamBackend *backend) { this->backend = backend; doingSHA1 = false;}
		virtual ~BinaryOutputStream() { delete backend; }
	
		virtual void write(const void *data, const size_t size, std::string_view name);
	
		virtual void writeEndianIndependent(const void *v, const size_t size, std::string_view name);
	
		virtual void writeSint8(const Sint8 v, std::string_view name) { this->write(&v, 1, name); }
		virtual void writeUint8(const Uint8 v, std::string_view name) { this->write(&v, 1, name); }
		virtual void writeSint16(const Sint16 v, std::string_view name) { this->writeEndianIndependent(&v, 2, name); }
		virtual void writeUint16(const Uint16 v, std::string_view name) { this->writeEndianIndependent(&v, 2, name); }
		virtual void writeSint32(const Sint32 v, std::string_view name) { this->writeEndianIndependent(&v, 4, name); }
		virtual void writeUint32(const Uint32 v, std::string_view name) { this->writeEndianIndependent(&v, 4, name); }
		virtual void writeFloat(const float v, std::string_view name) { this->writeEndianIndependent(&v, 4, name); }
		virtual void writeDouble(const double v, std::string_view name) { this->writeEndianIndependent(&v, 8, name); }
		virtual void writeText(const std::string &v, std::string_view name);
		
		virtual void flush(void) { backend->flush(); }
		
		virtual void writeEnterSection(std::string_view name) { }
		virtual void writeEnterSection(unsigned id) { }
		virtual void writeLeaveSection(size_t count = 1) { }
		virtual void writeUint16Sections(const Uint16 *values, size_t count, std::string_view name);
		
		void enableSHA1();
		void finishSHA1(Uint8 sha1[20]);
		
		virtual bool canSeek(void) { return true; }
		virtual void seekFromStart(int displacement) { backend->seekFromStart(displacement); }
		virtual void seekFromEnd(int displacement) { backend->seekFromEnd(displacement); }
		virtual void seekRelative(int displacement) { backend->seekRelative(displacement); }
		virtual size_t getPosition(void) { return backend->getPosition(); }
		virtual bool isEndOfStream(void) { return backend->isEndOfStream(); }
		virtual bool isValid(void) { return backend->isValid(); }
	};
	
	/// This class reads compressed data that was written by BinaryOutputStream.
	/// The name argument in most functions isn't used, and the writeEnterSection has no effect.
	/// Only the order in which you read the data to the stream is important.
	class BinaryInputStream : public InputStream
	{
	private:
		StreamBackend *backend;
		bool checkedReads = false;
		// Set at the file/network boundary, before any byte is interpreted.
		// Game and map code keep their own checks; this one runs as each value
		// leaves the save so a hostile file cannot skip them by using another loader.
		bool untrusted = false;
		void checkUint32(const std::string& name, Uint32 value) const;
		void checkReal(const std::string& name, double value) const;
		void checkText(const std::string& name, const std::string& value) const;

	public:
		// AI::JAVASCRIPT in src/common/AIImplementationId.h. Ids above this are
		// not controllers. Keep the two numbers equal.
		static constexpr Uint32 MaxSavedAIImplementation = 9;

		BinaryInputStream(StreamBackend *backend) { this->backend = backend; }
		virtual ~BinaryInputStream() { delete backend; }

		// Arm this for every map or save that did not come from this process's
		// own writer in the same address space: multiplayer rooms, downloaded
		// maps, and files the user opened.
		void validateUntrusted();

		class CheckedReads
		{
			BinaryInputStream *stream;
			bool previous;
		public:
			explicit CheckedReads(InputStream *input) : stream(dynamic_cast<BinaryInputStream *>(input)), previous(stream && stream->checkedReads)
			{
				if (stream) stream->checkedReads = true;
			}
			~CheckedReads() { if (stream) stream->checkedReads = previous; }
			CheckedReads(const CheckedReads&) = delete;
			CheckedReads& operator=(const CheckedReads&) = delete;
		};

		virtual void read(void *data, size_t size, const std::string name);
	
		virtual void readEndianIndependent(void *v, size_t size, const std::string name);
	
		virtual Sint8 readSint8(const std::string name) { Sint8 i; this->read(&i, 1, name); return i; }
		virtual Uint8 readUint8(const std::string name) { Uint8 i; this->read(&i, 1, name); return i; }
		virtual Sint16 readSint16(const std::string name) { Sint16 i; this->readEndianIndependent(&i, 2, name); return i; }
		virtual Uint16 readUint16(const std::string name) { Uint16 i; this->readEndianIndependent(&i, 2, name); return i; }
		virtual Sint32 readSint32(const std::string name) { Sint32 i; this->readEndianIndependent(&i, 4, name); return i; }
		virtual Uint32 readUint32(const std::string name)
		{
			Uint32 i;
			this->readEndianIndependent(&i, 4, name);
			if (untrusted) checkUint32(name, i);
			return i;
		}
		virtual float readFloat(const std::string name)
		{
			float f;
			this->readEndianIndependent(&f, 4, name);
			if (untrusted) checkReal(name, f);
			return f;
		}
		virtual double readDouble(const std::string name)
		{
			double d;
			this->readEndianIndependent(&d, 8, name);
			if (untrusted) checkReal(name, d);
			return d;
		}
		virtual std::string readText(const std::string name);
		
		virtual void readEnterSection(const std::string name) { }
		virtual void readEnterSection(unsigned id) { }
		virtual void readLeaveSection(size_t count = 1) { }
		
		virtual bool canSeek(void) { return true; }
		virtual void seekFromStart(int displacement) { backend->seekFromStart(displacement); }
		virtual void seekFromEnd(int displacement) { backend->seekFromEnd(displacement); }
		virtual void seekRelative(int displacement) { backend->seekRelative(displacement); }
		virtual size_t getPosition(void) { return backend->getPosition(); }
		virtual bool isEndOfStream(void) { return backend->isEndOfStream(); }
		virtual bool isValid(void) { return backend->isValid(); }
	};
}

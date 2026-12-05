// SPDX-License-Identifier: GPL-3.0-or-later
#include "Glob2Test.h"
#include <PackedArray.h>
#include <PackedRecords.h>
#include <cstring>
#include <random>

template <class U> static std::string pack(const std::vector<U> &values)
{
	auto *m = new GAGCore::MemoryStreamBackend;
	GAGCore::BinaryOutputStream s(m);
	GAGCore::PackedArray::write<U>(&s, values.size(), [&](size_t i) { return values[i]; });
	return m->takeContents();
}
template <class U> static std::vector<U> unpack(const std::string &bytes, size_t count)
{
	GAGCore::BinaryInputStream s(new GAGCore::MemoryStreamBackend(bytes.data(), bytes.size()));
	s.seekFromStart(0);
	std::vector<U> result(count);
	GAGCore::PackedArray::read<U>(&s, count, [&](size_t i, U v) { result[i] = v; });
	REQUIRE(s.getPosition() == bytes.size());
	return result;
}
TEST_SUITE("BinaryScalar")
{
	TEST_CASE("wire conversion preserves caller storage and supports unaligned buffers")
	{
		const Uint32 original = 0x12345678;
		auto* memory = new GAGCore::MemoryStreamBackend;
		GAGCore::BinaryOutputStream output(memory);
		output.writeEndianIndependent(&original, sizeof(original), "word");
		CHECK(original == 0x12345678);
		auto bytes = memory->takeContents();
		CHECK(bytes == std::string("\x12\x34\x56\x78", 4));
		GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(std::move(bytes)));
		alignas(Uint32) std::array<Uint8, 5> buffer{};
		input.readEndianIndependent(buffer.data() + 1, sizeof(Uint32), "word");
		Uint32 decoded;
		std::memcpy(&decoded, buffer.data() + 1, sizeof(decoded));
		CHECK(decoded == original);
	}
}

TEST_SUITE("PackedArray")
{
	TEST_CASE_TEMPLATE("all widths, wraparound, random values and block boundaries [save-format]",
					   U, Uint8, Uint16, Uint32, Uint64)
	{
		std::mt19937_64 random(713);
		for (size_t n : {0u, 1u, 2u, 255u, 4095u, 4096u, 4097u, 8193u})
			for (int pattern = 0; pattern < 6; ++pattern)
			{
				std::vector<U> a(n);
				for (size_t i = 0; i < n; ++i)
					a[i] = pattern == 0   ? U(0)
						   : pattern == 1 ? U(-1)
						   : pattern == 2 ? U(i)
						   : pattern == 3 ? U(0 - i)
						   : pattern == 4 ? U(random())
										  : U(i / 93);
				const auto bytes = pack(a);
				CHECK(unpack<U>(bytes, n) == a);
				CHECK(bytes == pack(a));
				CHECK(bytes.size() <= n * sizeof(U) + 5 * ((n + 4095) / 4096));
			}
	}
	// Golden bytes guard the durable wire contract independently of the reader.
	TEST_CASE("format 128 golden blocks [save-format][golden]")
	{
		const auto bytes = [](std::initializer_list<unsigned> values)
		{
			std::string result;
			for (unsigned value : values)
				result.push_back(static_cast<char>(value));
			return result;
		};
		CHECK(pack<Uint16>({0x1234}) == bytes({0, 0, 0, 0, 2, 0x12, 0x34}));
		CHECK(pack<Uint16>({0x1234, 0x1234, 0x1234}) == bytes({1, 0, 0, 0, 2, 0x12, 0x34}));
		// First word, +1, three repeats, -1. Modular wrap at both uint16 limits.
		const std::vector<Uint16> wrap = {65535, 0, 0, 0, 0, 65535};
		const auto delta = bytes({2, 0, 0, 0, 6, 0xff, 0xff, 2, 0, 3, 1});
		CHECK(pack(wrap) == delta);
		CHECK(unpack<Uint16>(delta, wrap.size()) == wrap);
		// Two uint8 values tie the delta size: raw must win deterministically.
		CHECK(pack<Uint8>({0, 1}) == bytes({0, 0, 0, 0, 2, 0, 1}));
		CHECK(pack<Uint32>({0x12345678}) == bytes({0, 0, 0, 0, 4, 0x12, 0x34, 0x56, 0x78}));
		CHECK(pack<Uint64>({0x0123456789abcdefULL}) ==
			  bytes({0, 0, 0, 0, 8, 1, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef}));
	}
	TEST_CASE_TEMPLATE("deferred encoding matches immediate bytes for all patterns [save-format]",
					   U, Uint8, Uint16, Uint32, Uint64)
	{
		std::mt19937_64 random(714);
		for (size_t count : {0u, 1u, 4095u, 4096u, 4097u, 8193u})
			for (unsigned pattern = 0; pattern < 6; ++pattern)
			{
				std::vector<U> values(count);
				for (size_t i = 0; i < count; ++i)
					values[i] = pattern == 0   ? U(0)
								: pattern == 1 ? U(-1)
								: pattern == 2 ? U(i)
								: pattern == 3 ? U(0 - i)
								: pattern == 4 ? U(random())
											   : U(i / 93);
				const auto expected = pack(values);
				GAGCore::DeferredStream capture;
				GAGCore::PackedArray::write<U>(&capture, count,
											   [&](size_t i) { return values[i]; });
				values.assign(count, 42); // Finalization must not refer to the source.
				auto snapshot = capture.takeSnapshot();
				auto output = snapshot.finish();
				std::string actual(output.size(), '\0');
				output.readAt(0, actual.data(), actual.size());
				CHECK(actual == expected);
			}
	}
	TEST_CASE("an invalid delta block publishes no values [save-format]")
	{
		const std::vector<Uint32> values = {10, 11, 12, 13};
		auto bytes = pack(values);
		REQUIRE(bytes[0] == GAGCore::PackedArray::Delta);
		bytes.back() = char(128); // Incomplete last token, after valid earlier values.
		GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(std::move(bytes)));
		size_t calls = 0;
		CHECK_THROWS(GAGCore::PackedArray::read<Uint32>(&input, values.size(),
			[&](size_t, Uint32) { ++calls; }));
		CHECK(calls == 0);
	}
	TEST_CASE("reject truncated, overflowing and invalid blocks before out of bounds writes "
			  "[save-format]")
	{
		const auto bytes = pack(std::vector<Uint64>{0, 1, 1, 1, UINT64_MAX, 0, 0, 0, 0, 0, 0, 0});
		for (size_t n = 0; n < bytes.size(); ++n)
			CHECK_THROWS(unpack<Uint64>(bytes.substr(0, n), 12));
		auto corrupt = bytes;
		corrupt[0] = 3;
		CHECK_THROWS(unpack<Uint64>(corrupt, 12));
		corrupt = bytes;
		corrupt[1] = 127;
		CHECK_THROWS(unpack<Uint64>(corrupt, 12));
		corrupt = bytes;
		corrupt[4] = 0;
		CHECK_THROWS(unpack<Uint64>(corrupt, 12));
		for (const std::vector<Uint8> &b : {std::vector<Uint8>{128, 128, 128},
											std::vector<Uint8>{255, 2}, std::vector<Uint8>{128, 0}})
		{
			size_t p = 0;
			CHECK_THROWS(GAGCore::PackedArray::readVarint<Uint8>(b, p));
		}
		// Delta zero-run exceeding the expected count; trailing payload; short raw.
		CHECK_THROWS(unpack<Uint8>(std::string("\2\0\0\0\3\0\0\177", 8), 8));
		CHECK_THROWS(unpack<Uint8>(std::string("\1\0\0\0\2\0\0", 7), 8));
		CHECK_THROWS(unpack<Uint8>(std::string("\0\0\0\0\1\0", 6), 8));
	}
}

TEST_SUITE("PackedRecords")
{
	TEST_CASE("a short row decoder stops before the next record [save-format]")
	{
		auto* memory = new GAGCore::MemoryStreamBackend;
		GAGCore::BinaryOutputStream output(memory);
		GAGCore::PackedRecords::write(&output, 2, 8, [](auto* row, size_t) {
			row->writeUint32(1, "first");
			row->writeUint32(2, "second");
		});
		GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(memory->takeContents()));
		size_t calls = 0;
		CHECK_THROWS(GAGCore::PackedRecords::read(&input, 2, 8, [&](auto* row, size_t) {
			++calls;
			row->readUint32("first");
		}));
		CHECK(calls == 1);
	}
    TEST_CASE("large unit history rows retain bounded batches and exact continuation [save-format]")
    {
        for(const size_t rowBytes:{size_t(8+16*4096),size_t(256*1024),GAGCore::PackedRecords::maxRowBytes}) {
        const size_t count=GAGCore::PackedRecords::rowsPerBatch(rowBytes)+1;
        CHECK(GAGCore::PackedRecords::rowsPerBatch(rowBytes)*rowBytes<=GAGCore::PackedRecords::maxBatchBytes);
        const auto writeRow=[rowBytes](GAGCore::OutputStream* stream,size_t row) {
            for(size_t word=0;word<rowBytes/4;++word) stream->writeUint32(Uint32(row*7919+word),"value");
        };
        auto* memory=new GAGCore::MemoryStreamBackend;
        GAGCore::BinaryOutputStream output(memory);
        GAGCore::PackedRecords::write(&output,count,rowBytes,writeRow);
        const auto expected=memory->takeContents();
        if(rowBytes==8+16*4096) {
            // Independent historical transpose: its wire batches were always 256.
            auto* oldMemory=new GAGCore::MemoryStreamBackend;
            GAGCore::BinaryOutputStream oldOutput(oldMemory);
            for(size_t off=0;off<count;off+=256) {
                const size_t n=std::min(size_t(256),count-off);
                for(size_t word=0;word<rowBytes/4;++word)
                    GAGCore::PackedArray::write<Uint32>(&oldOutput,n,[&](size_t row) { return Uint32((off+row)*7919+word); });
            }
            CHECK(oldMemory->takeContents()==expected);
        }
        GAGCore::DeferredStream deferred;
        GAGCore::PackedRecords::write(&deferred,count,rowBytes,writeRow);
        auto finalized=deferred.takeSnapshot().finish();
        std::string captured(finalized.size(),'\0'); finalized.readAt(0,captured.data(),captured.size());
        CHECK(captured==expected);
        GAGCore::BinaryInputStream input(new GAGCore::MemoryStreamBackend(expected.data(),expected.size()));
        input.seekFromStart(0);
        bool exact=true;
        GAGCore::PackedRecords::read(&input,count,rowBytes,[&](GAGCore::InputStream* stream,size_t row) {
            for(size_t word=0;word<rowBytes/4;++word) exact&=stream->readUint32("value")==Uint32(row*7919+word);
        });
        CHECK(exact); CHECK(input.getPosition()==expected.size());
        CHECK_THROWS(GAGCore::PackedRecords::write(&output,1,GAGCore::PackedRecords::maxRowBytes+4,writeRow));
        CHECK_THROWS(GAGCore::PackedRecords::read(&input,1,GAGCore::PackedRecords::maxRowBytes+4,
            [](GAGCore::InputStream*,size_t) {}));
        for(size_t invalid:{size_t(0),size_t(3)}) {
            CHECK_THROWS(GAGCore::PackedRecords::write(&output,1,invalid,writeRow));
            CHECK_THROWS(GAGCore::PackedRecords::read(&input,1,invalid,[](GAGCore::InputStream*,size_t) {}));
        }
        }
    }
}

TEST_SUITE("DeferredSnapshot")
{
	TEST_CASE("deferred arrays own contents and relocate offsets [save-format]")
	{
		GAGCore::DeferredStream capture;
		std::vector<Uint16> v(8192, 42);
		capture.writeOffset32(0, "bodyOffset");
		GAGCore::PackedArray::write<Uint16>(&capture, v.size(), [&](size_t i) { return v[i]; });
		capture.writeUint32(123, "mapOffset"); // Names alone must not register a pointer.
		auto end = capture.getPosition();
		capture.seekFromStart(0);
		capture.writeOffset32(end, "bodyOffset");
		v.assign(v.size(), 123);
		auto snapshot = capture.takeSnapshot();
		auto result = snapshot.finish();
		GAGCore::BinaryInputStream input(new GAGCore::ChunkedStreamBackend(std::move(result)));
		auto offset = input.readUint32("mapOffset");
		std::vector<Uint16> decoded(v.size());
		GAGCore::PackedArray::read<Uint16>(&input, decoded.size(),
										   [&](size_t i, Uint16 value) { decoded[i] = value; });
		CHECK(decoded == std::vector<Uint16>(v.size(), 42));
		CHECK(input.readUint32("mapOffset") == 123);
		CHECK(input.getPosition() == offset);
	}
}

// The production serializers write through Serializer::write, which tests override to keep the bytes. No file or
// write buffer is used, so writing through the file writer itself is unexpected.
#include "CppUTest/TestHarness.h"
#include "storage/storage_manager.h"
#include <cstdlib>
#include <source_location>

namespace {
[[noreturn]] void unexpectedFileWrite(std::source_location caller = std::source_location::current()) {
	FAIL((SimpleString("Unexpected file write in parameter test: ") + caller.function_name()).asCharString());
	std::abort();
}
} // namespace

FileWriter::FileWriter() : writeClusterBuffer(nullptr), bufferSize(0) {
	resetWriter();
}
FileWriter::FileWriter(bool /*inMem*/) : FileWriter() {
	memoryBased = true;
}
FileWriter::~FileWriter() = default;
void FileWriter::resetWriter() {
	fileWriteBufferCurrentPos = 0;
	fileTotalBytesWritten = 0;
	fileAccessFailedDuringWrite = false;
	reportedError = Error::NONE;
}
// The production signatures are kept, so these can't be static.
// NOLINTBEGIN(readability-convert-member-functions-to-static)
void FileWriter::writeChars(char const* /*output*/) {
	unexpectedFileWrite();
}
Error FileWriter::closeAfterWriting(char const* /*path*/, char const* /*beginningString*/, char const* /*endString*/) {
	unexpectedFileWrite();
}
// NOLINTEND(readability-convert-member-functions-to-static)

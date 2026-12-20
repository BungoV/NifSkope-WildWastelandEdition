#pragma once

#include "include/fslod_format.h"

#include <QString>
#include <QtGlobal>
#include <vector>

/*! Wave 294 (#4): DirectStorage / GDeflate-Compatible 64 KiB Streaming Container (`.lodds` v1)
 *  Spider-Man 2 / Forza / UE5.4+ style:
 *   - Splits any LOD streaming file (`.lodo`, `.lodml`, `.lodmt`) into independent 64 KiB tiles
 *   - Multi-threaded per-tile compression with per-tile raw CRC32 and uncompressed fallback
 *   - Ready for lock-free parallel GPU / DirectStorage decompression with zero CPU hitching. */

struct LodGDeflateStream {
	FsLod::GDeflateStreamHeader header{};
	std::vector<FsLod::GDeflateChunkDesc> chunks;
	std::vector<quint8> compPayload;
};

//! Compress a raw byte buffer into independent 64 KiB DirectStorage-ready chunks (multi-threaded).
bool lodGDeflatePackBuffer( const quint8 * rawData, size_t rawSize, LodGDeflateStream & outStream,
	int zstdLevel = 3, QString * errorOut = nullptr );

//! Decompress one independent 64 KiB chunk by index and verify its raw CRC32.
bool lodGDeflateUnpackChunk( const LodGDeflateStream & stream, size_t chunkIdx,
	std::vector<quint8> & outRaw, QString * errorOut = nullptr );

//! Pack an on-disk file (e.g. `.lodo`, `.lodml`, `.lodmt`) into a `.lodds` v1 streaming container.
bool lodGDeflatePackFile( const QString & inPath, const QString & outPath,
	LodGDeflateStream * statsOut = nullptr, QString * errorOut = nullptr );

//! Serialize / validate CRC32-verified `.lodds` v1 container.
bool lodGDeflateWrite( const QString & outPath, const LodGDeflateStream & stream, QString * errorOut = nullptr );
bool lodGDeflateRead( const QString & inPath, LodGDeflateStream & outStream, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodGDeflateRunSelfTest( QString & logOut );

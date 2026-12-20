#pragma once

#include "include/fslod_format.h"

#include <QString>
#include <QtGlobal>
#include <vector>

/*! Wave 292 (#4): Always-Resident LOD Texture Mip-Tail Pack (`.lodmt` v1)
 *  Spider-Man 2 / Cyberpunk / UE5 style:
 *   - Extracts all low mips (<= maxTailDim, default 64x64) from every `.dds` LOD sheet
 *     (supports DX9 DXT1/DXT3/DXT5/ATI1/ATI2 and DX10 BC1/BC3/BC4/BC5/BC7/RGBA8 + Texture2DArray)
 *   - Packs them into ONE sequential, CRC32-verified `.lodmt` file with O(1) FNV-1a 64-bit lookup
 *   - Guarantees zero missing/pop-in textures on fast travel or fast camera turns at minimal VRAM. */

struct LodMipTailPack {
	FsLod::MipTailHeader header{};
	std::vector<FsLod::MipTailEntry> entries;
	std::vector<quint8> payload;
	quint64 sourceTotalBytes = 0;  //!< total bytes of source full-res DDS files scanned
	quint32 skippedFiles = 0;      //!< non-DDS or unrecognized DDS files skipped
};

//! Canonical 64-bit FNV-1a hash of a normalized (lowercased, forward-slash) relative texture path.
quint64 lodMipTailHashPath( const QString & relPath );

//! Scan `lodDir` recursively for `.dds` files and pack all mips <= `maxTailDim` into `outPack`.
bool lodMipTailBuildFromDir( const QString & lodDir, LodMipTailPack & outPack,
	quint32 maxTailDim = 64u, QString * errorOut = nullptr );

//! Extract the low-mip tail (<= maxTailDim) from a single DDS byte buffer into `outPack`.
bool lodMipTailAppendDds( LodMipTailPack & pack, const QString & relPath,
	const quint8 * ddsData, size_t ddsSize, quint32 maxTailDim = 64u );

//! O(log N) binary-search lookup of a texture's resident mip tail by relative path.
const FsLod::MipTailEntry * lodMipTailFind( const LodMipTailPack & pack, const QString & relPath );

//! Serialize / validate CRC32-verified `.lodmt` v1 container.
bool lodMipTailWrite( const QString & outPath, const LodMipTailPack & pack, QString * errorOut = nullptr );
bool lodMipTailRead( const QString & inPath, LodMipTailPack & outPack, QString * errorOut = nullptr );

//! Self-test gate (folded into lodplan-selftest). Returns 0 on PASS, 1 on FAIL.
int lodMipTailRunSelfTest( QString & logOut );

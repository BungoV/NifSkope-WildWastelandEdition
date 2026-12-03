
#ifndef ESMFILE_HPP_INCLUDED
#define ESMFILE_HPP_INCLUDED

#include "common.hpp"
#include "filebuf.hpp"

#include <unordered_map>

class ESMFile
{
 public:
  struct ESMRecord
  {
    unsigned int  type;         // 0x50555247 ("GRUP") if group
    unsigned int  flags;        // group label if group
    unsigned int  formID;       // group type if group
    unsigned int  parent;       // form ID of parent group or record
    unsigned int  children;     // form ID of first child record or group
    unsigned int  next;         // form ID of next record in this group
    unsigned int  srcFile;      // input file index of the winning version
    const unsigned char *fileData;      // pointer to record in file buffer
    ESMRecord()
      : type(0xFFFFFFFFU), flags(0), formID(0U), parent(0),
        children(0), next(0), srcFile(0), fileData(nullptr)
    {
    }
    inline bool operator==(const char *s) const
    {
      return FileBuffer::checkType(type, s);
    }
  };
  class ESMField : public FileBuffer
  {
   public:
    unsigned int  type;
    unsigned int  dataRemaining;
    ESMField(ESMFile& f, const ESMRecord& r);
    ESMField(ESMFile& f, unsigned int formID);
    // constructor that accepts a const ESMFile,
    // but does not support compressed records
    ESMField(const ESMRecord& r, const ESMFile& f);
    bool next();
    inline bool operator==(const char *s) const
    {
      return FileBuffer::checkType(type, s);
    }
  };
  class CDBRecord : public FileBuffer
  {
   public:
    unsigned int  type;
    unsigned int  recordsRemaining;
    unsigned int  dataRemaining;
    unsigned int  stringTableSize;
    const char    *stringTable;
    CDBRecord(ESMField& f);
    bool next();
    inline bool operator==(const char *s) const
    {
      return FileBuffer::checkType(type, s);
    }
    inline const char *getStringFromTable(unsigned int offs) const
    {
      if (offs >= stringTableSize) [[unlikely]]
        return "";
      return (stringTable + offs);
    }
  };
  struct ESMVCInfo
  {
    unsigned int  year;
    unsigned int  month;
    unsigned int  day;
    unsigned int  userID1;
    unsigned int  userID2;
    unsigned int  formVersion;
    unsigned int  vcInfo2;
  };
 protected:
  unsigned int  recordHdrSize;  // 20 for Oblivion, 24 for Fallout 3 and newer
  // 0x00: Oblivion
  // 0x02: Fallout 3/New Vegas
  // 0x0F: Fallout 3/New Vegas DLC
  // 0x28: Skyrim (2011)
  // 0x2B: Skyrim DLC
  // 0x2C: Skyrim Special Edition (2016)
  // 0x83: Fallout 4
  // 0xC0: Fallout 76 (Wild Appalachia?)
  // 0xC1: Fallout 76 (Nuclear Winter?)
  // 0xC2: Fallout 76 (Wastelanders)
  // 0xC3: Fallout 76 (Steel Dawn and newer)
  // 0xC5: Fallout 76 (The Pitt and newer?)
  // > 0xFF: Starfield
  unsigned int  esmVersion;
  unsigned int  esmFlags;       // 0x80: localized strings
  unsigned int  zlibBufRecord;
  std::uint32_t *pluginMap;
  std::uint32_t *formIDMap;
  ESMRecord     *recordBuf;
  size_t        recordBufSize;
  std::vector< std::vector< unsigned char > > zlibBuf;
  std::vector< FileBuffer * > esmFiles;
  // per input file: top-byte -> load-order file index (from TES4 MAST);
  // identity for files without masters, so Bethesda-style aligned lists
  // load exactly as before
  std::vector< std::vector< std::uint32_t > > masterMaps;
  // light slot -> input file index (light plugins live at FE + slot)
  std::vector< std::uint32_t > lightFiles;
 public:
  // lane PERFFIX4 (PREVISSTALE2): an earlier version of an overridden REFR,
  // kept so a previs check can compare it with the winning version
  struct PriorVersion
  {
    unsigned int  srcFile;
    unsigned int  flags;
    const unsigned char *fileData;
  };
 protected:
  std::unordered_map< unsigned int, std::vector< PriorVersion > > priorRefs;
  inline ESMRecord& insertFormID(unsigned int formID);
  const unsigned char *uncompressRecord(ESMRecord& r);
  ESMFile(const char *fileNames, bool enableZLibCache,
          const std::vector< std::pair< const unsigned char *, size_t > > *images);
  unsigned int loadRecords(size_t& groupCnt, FileBuffer& buf, size_t endPos,
                           unsigned int parent, const std::uint32_t *fidMap,
                           unsigned int fileIdx);
 public:
  // fileNames can be a single ESM file, or a comma separated list
  ESMFile(const char *fileNames, bool enableZLibCache = false);
  // lane SKYTOP1: the same list, each file read from an image in memory
  // (images[i] = {data, size}, kept alive by the caller) instead of from disk
  ESMFile(const char *fileNames,
          const std::vector< std::pair< const unsigned char *, size_t > >& images);
  virtual ~ESMFile();
  // translate a raw form ID read from record r's DATA into the load-order
  // mapped ID space (identity when r's file lists no resolvable masters)
  unsigned int mapFormID(const ESMRecord& r, unsigned int rawID) const;
  // input file index of a mapped form ID (FE IDs resolve through the light
  // slot); 0xFFFFFFFF for an unknown light slot
  unsigned int getFormIDFile(unsigned int formID) const;
  // lane LODL5: the inverse of getFormIDFile + getFormIDLocal -- the mapped
  // ID of local ID localID in input file fileIdx (a light plugin gets FE +
  // its slot); 0 when fileIdx is no input file or a light plugin's local ID
  // does not fit its 12 bits
  unsigned int makeFormID(unsigned int fileIdx, unsigned int localID) const;
  inline size_t getFileCount() const
  {
    return esmFiles.size();
  }
  // the ID inside its plugin, as facegen / previs file names spell it
  static inline unsigned int getFormIDLocal(unsigned int formID)
  {
    return formID & ((formID >> 24) == 0xFEU ? 0x00000FFFU : 0x00FFFFFFU);
  }
  const ESMRecord& getRecord(unsigned int formID) const;
  // returns NULL if the record does not exist
  inline const ESMRecord *findRecord(unsigned int formID) const
  {
    const std::uint32_t *p = pluginMap + (((formID >> 24) & 0xFFU) * 3U);
    if (formID < p[0] || formID > p[1]) [[unlikely]]
      return nullptr;
    std::uint32_t n = formIDMap[(formID + p[2]) & 0xFFFFFFFFU];
    if (n & 0x80000000U) [[unlikely]]
      return nullptr;
    return recordBuf + n;
  }
  inline ESMRecord *findRecord(unsigned int n)
  {
    return const_cast< ESMRecord * >(((const ESMFile *) this)->findRecord(n));
  }
  inline const ESMRecord& operator[](size_t n) const
  {
    return *(findRecord(n));
  }
  inline const ESMRecord *getRecordPtr(unsigned int formID) const
  {
    return findRecord(formID);
  }
  // lane PERFFIX4: the versions of an overridden REFR that lost, in load
  // order (NULL if it was never overridden)
  inline const std::vector< PriorVersion > *getPriorVersions(
      unsigned int formID) const
  {
    auto  i = priorRefs.find(formID);
    return (i == priorRefs.end() ? nullptr : &(i->second));
  }
  // encoding is (year - 2000) * 512 + (month * 32) + day for FO4 and newer
  unsigned short getRecordTimestamp(unsigned int formID) const;
  unsigned short getRecordUserID(unsigned int formID) const;
  inline unsigned short getRecordFormVersion(const ESMRecord& r) const
  {
    if (!esmVersion)
      return 0;
    return FileBuffer::readUInt16Fast(r.fileData + 20);
  }
  inline unsigned int getESMVersion() const
  {
    return esmVersion;
  }
  inline unsigned int getESMFlags() const
  {
    return esmFlags;
  }
  inline unsigned int getRecordHeaderSize() const
  {
    return recordHdrSize;
  }
  inline bool getIsLocalized() const
  {
    return bool(esmFlags & 0x80);
  }
  void getVersionControlInfo(ESMVCInfo& f, const ESMRecord& r) const;
};

#endif


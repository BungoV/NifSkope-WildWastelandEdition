
#include "common.hpp"
#include "zlib.hpp"
#include "esmfile.hpp"

inline ESMFile::ESMRecord & ESMFile::insertFormID(unsigned int formID)
{
  const std::uint32_t *p = pluginMap + (((formID >> 24) & 0xFFU) * 3U);
  if (formID < p[0] || formID > p[1])
    errorMessage("internal error: invalid form ID");
  std::uint32_t&  n = formIDMap[(formID + p[2]) & 0xFFFFFFFFU];
  if (n & 0x80000000U) [[likely]]
  {
    n = std::uint32_t(recordBufSize);
    return recordBuf[recordBufSize++];
  }
  if (n >= recordBufSize)
    errorMessage("internal error: invalid record index");
  return recordBuf[n];
}

const unsigned char * ESMFile::uncompressRecord(ESMRecord& r)
{
  if (r.formID == zlibBufRecord)
    return zlibBuf.back().data();
  unsigned int  compressedSize;
  {
    FileBuffer  buf(r.fileData + 4, 4);
    compressedSize = buf.readUInt32();
  }
  if (compressedSize < 10)
    errorMessage("invalid compressed record size");
  unsigned int  offs = recordHdrSize;
  FileBuffer  buf(r.fileData, compressedSize + offs);
  compressedSize = compressedSize - 4;
  buf.setPosition(offs);
  unsigned int  uncompressedSize = buf.readUInt32();
  zlibBufRecord = 0xFFFFFFFFU;
  zlibBuf.back().resize(size_t(offs) + uncompressedSize);
  unsigned char *p = zlibBuf.back().data();
  std::memcpy(p, buf.data(), offs);
  p[4] = (unsigned char) (uncompressedSize & 0xFF);
  p[5] = (unsigned char) ((uncompressedSize >> 8) & 0xFF);
  p[6] = (unsigned char) ((uncompressedSize >> 16) & 0xFF);
  p[7] = (unsigned char) ((uncompressedSize >> 24) & 0xFF);
  p[10] = p[10] & 0xFB;         // clear compressed record flag
  unsigned int  recordSize =
      (unsigned int) ZLibDecompressor::decompressData(
                         p + offs, uncompressedSize,
                         buf.data() + (offs + 4), compressedSize);
  if (recordSize != uncompressedSize)
    errorMessage("invalid compressed record size");
  if (zlibBuf.size() < zlibBuf.capacity())
  {
    zlibBuf.emplace_back();
    r.flags = r.flags & ~0x00040000U;
    r.fileData = p;
  }
  zlibBufRecord = r.formID;
  return p;
}

// load-order form ID remapping: rewrite the top (plugin index) byte; a
// target marked light (bit 31, slot in the low 12 bits) gets the game's
// FE + 12-bit slot + 12-bit local ID instead
static inline unsigned int remapESMFormID(unsigned int id,
                                          const std::uint32_t *m)
{
  std::uint32_t t = m[(id >> 24) & 0xFFU];
  if (t & 0x80000000U) [[unlikely]]
    return 0xFE000000U | ((t & 0xFFFU) << 12) | (id & 0x00000FFFU);
  return (t << 24) | (id & 0x00FFFFFFU);
}

unsigned int ESMFile::getFormIDFile(unsigned int formID) const
{
  if ((formID >> 24) == 0xFEU && !lightFiles.empty())
  {
    size_t  slot = (formID >> 12) & 0xFFFU;
    return (slot < lightFiles.size() ? lightFiles[slot] : 0xFFFFFFFFU);
  }
  return formID >> 24;
}

unsigned int ESMFile::makeFormID(unsigned int fileIdx,
                                 unsigned int localID) const
{
  if (fileIdx >= esmFiles.size())
    return 0U;
  for (size_t slot = 0; slot < lightFiles.size(); slot++)
  {
    if (lightFiles[slot] == fileIdx)
    {
      if (localID > 0x00000FFFU)
        return 0U;
      return 0xFE000000U | (std::uint32_t(slot) << 12) | localID;
    }
  }
  if (fileIdx >= 0xFEU || localID > 0x00FFFFFFU)
    return 0U;
  return (fileIdx << 24) | localID;
}

unsigned int ESMFile::loadRecords(
    size_t& groupCnt, FileBuffer& buf, size_t endPos, unsigned int parent,
    const std::uint32_t *fidMap, unsigned int fileIdx)
{
  ESMRecord *prv = nullptr;
  unsigned int  r = 0U;
  while (buf.getPosition() < endPos)
  {
    if ((buf.getPosition() + recordHdrSize) > endPos)
      errorMessage("end of group in ESM input file");
    const unsigned char *p = buf.getReadPtr();
    unsigned int  recordType = buf.readUInt32Fast();
    unsigned int  recordSize = buf.readUInt32Fast();
    unsigned int  flags = buf.readUInt32Fast();
    unsigned int  formID = buf.readUInt32Fast();
    // skip version control info
    buf.setPosition(buf.getPosition() + (recordHdrSize - 16));
    unsigned int  n;
    if (FileBuffer::checkType(recordType, "GRUP"))
    {
      n = (unsigned int) groupCnt | 0x80000000U;
      groupCnt++;
      // group labels of types 1 (world children), 6-10 (cell/topic
      // children) are form IDs and must live in the mapped space too
      if (formID == 1U || (formID >= 6U && formID <= 10U))
        flags = remapESMFormID(flags, fidMap);
    }
    else
    {
      formID = remapESMFormID(formID, fidMap);
      n = formID;
    }
    ESMRecord&  esmRecord = insertFormID(n);
    if (!esmRecord.fileData) [[likely]]
    {
      esmRecord.parent = parent;
      if (prv)
        prv->next = n;
      prv = &esmRecord;
      if (!r)
        r = n;
    }
    if (n != 0U && esmRecord.fileData &&
        FileBuffer::checkType(recordType, "REFR") &&
        FileBuffer::checkType(esmRecord.type, "REFR"))
    {
      // lane PERFFIX4: keep the losing version of an overridden ref
      priorRefs[n].push_back(
          { esmRecord.srcFile, esmRecord.flags, esmRecord.fileData });
    }
    if (n != 0U || !esmRecord.fileData) [[likely]]
    {
      esmRecord.type = recordType;
      esmRecord.flags = flags;
      esmRecord.formID = formID;
      esmRecord.srcFile = fileIdx;
      esmRecord.fileData = p;
    }
    if (FileBuffer::checkType(recordType, "GRUP"))
    {
      esmRecord.children =
          loadRecords(groupCnt, buf,
                      buf.getPosition() + recordSize - recordHdrSize, n,
                      fidMap, fileIdx);
    }
    else if (recordSize > 0)
    {
      if (recordSize < 6 || (buf.getPosition() + recordSize) > endPos)
        errorMessage("invalid ESM record size");
      buf.setPosition(buf.getPosition() + recordSize);
    }
  }
  return r;
}

unsigned int ESMFile::mapFormID(const ESMRecord& r, unsigned int rawID) const
{
  if (r.srcFile < masterMaps.size()) [[likely]]
    return remapESMFormID(rawID, masterMaps[r.srcFile].data());
  return rawID;
}

ESMFile::ESMFile(const char *fileNames, bool enableZLibCache)
  : ESMFile(fileNames, enableZLibCache, nullptr)
{
}

ESMFile::ESMFile(
    const char *fileNames,
    const std::vector< std::pair< const unsigned char *, size_t > >& images)
  : ESMFile(fileNames, false, &images)
{
}

ESMFile::ESMFile(
    const char *fileNames, bool enableZLibCache,
    const std::vector< std::pair< const unsigned char *, size_t > > *images)
  : recordHdrSize(0),
    esmVersion(0),
    esmFlags(0),
    zlibBufRecord(0xFFFFFFFFU),
    pluginMap(nullptr),
    formIDMap(nullptr),
    recordBuf(nullptr),
    recordBufSize(0)
{
  try
  {
    pluginMap = new std::uint32_t[0x0300];
    for (size_t i = 0; i < 0x0300; i = i + 3)
    {
      pluginMap[i] = 0xFFFFFFFFU;       // minimum form ID
      pluginMap[i + 1] = 0U;            // maximum form ID
      pluginMap[i + 2] = 0U;            // formIDMap offset
    }
    std::vector< std::string >  tmpFileNames;
    std::string fileName;
    for (size_t i = 0; fileNames[i] != '\0'; i++)
    {
      if (fileName.length() > 4)
      {
        if (fileNames[i] == ',' && fileNames[i - 4] == '.' &&
            (fileNames[i - 3] == 'E' || fileNames[i - 3] == 'e') &&
            (fileNames[i - 2] == 'S' || fileNames[i - 2] == 's') &&
            (fileNames[i - 1] == 'M' || fileNames[i - 1] == 'm' ||
             fileNames[i - 1] == 'P' || fileNames[i - 1] == 'p' ||
             fileNames[i - 1] == 'L' || fileNames[i - 1] == 'l'))
        {
          tmpFileNames.push_back(fileName);
          fileName.clear();
          continue;
        }
      }
      fileName += fileNames[i];
    }
    if (!fileName.empty())
      tmpFileNames.push_back(fileName);
    if (tmpFileNames.size() < 1)
      errorMessage("ESMFile: no input files");
    esmFiles.resize(tmpFileNames.size(), nullptr);
    for (size_t i = 0; i < tmpFileNames.size(); i++)
    {
      const char  *fName = tmpFileNames[i].c_str();
      if (images && i < images->size())
        esmFiles[i] = new FileBuffer((*images)[i].first, (*images)[i].second);
      else
        esmFiles[i] = new FileBuffer(fName);
      if (!FileBuffer::checkType(esmFiles[i]->readUInt32(), "TES4"))
        throw NifSkopeError("input file %s is not in ESM format", fName);
      (void) esmFiles[i]->readUInt32();
      esmFlags = esmFiles[i]->readUInt32();
      if (esmFiles[i]->readUInt32() != 0U)
        throw NifSkopeError("%s: invalid ESM file header", fName);
      (void) esmFiles[i]->readUInt32();
      unsigned int  tmp = esmFiles[i]->readUInt16();
      if (tmp < 0x1000)
      {
        recordHdrSize = 24;
        esmVersion = tmp;
      }
      else if (tmp == 0x4548)           // "HE"
      {
        recordHdrSize = 20;
        esmVersion = 0x00;
      }
      else
      {
        throw NifSkopeError("%s: invalid ESM file header", fName);
      }
    }

    /* Load-order form ID remapping: a plugin's stored top bytes index its
     * own TES4 MAST list, not our input list. Build per-file byte maps
     * (master basename -> position in the input list; identity when a
     * master is absent, preserving the old raw-prefix behaviour). The
     * file's own records use the byte after its last master.
     *
     * ESMFIX1: in the Creation Engine games up to Fallout 4 (form version
     * below 0xC0) EVERY index at or beyond the master count names the
     * plugin itself -- the game's rule, and xEdit's
     * (TwbFile.FileFileIDtoLoadOrderFileID: FullSlot < MasterCount -> that
     * master, else the file's own slot). A plugin saved with FF-prefixed
     * IDs over one master (TestWorldspace.esp, 483 records) is legal and
     * loads in game; it used to be refused whole as "invalid form ID".
     * Fallout 76 / Starfield files (form version >= 0xC0) keep the old
     * mapping and the old refusal. */
    std::vector< unsigned char >  ownBeyondMasters(esmFiles.size(), 0);
    // input index -> light slot | 0x80000000 (0 = full plugin)
    std::vector< std::uint32_t >  lightTag(esmFiles.size(), 0U);
    std::vector< std::string > baseNames(tmpFileNames.size());
    for (size_t i = 0; i < tmpFileNames.size(); i++)
    {
      const std::string&  s = tmpFileNames[i];
      size_t  o = s.find_last_of("/\\");
      std::string b = (o == std::string::npos ? s : s.substr(o + 1));
      for (size_t k = 0; k < b.length(); k++)
        b[k] = char(std::tolower((unsigned char) b[k]));
      baseNames[i] = b;
    }
    const char  *lightEnv = std::getenv("WW_ESM_LIGHT_RED");
    const bool  lightRed = (lightEnv && std::strcmp(lightEnv, "full") == 0);
    lightFiles.clear();
    masterMaps.resize(esmFiles.size());
    for (size_t i = 0; i < esmFiles.size(); i++)
    {
      std::vector< std::uint32_t >& m = masterMaps[i];
      m.resize(256);
      for (size_t k = 0; k < 256; k++)
        m[k] = std::uint32_t(k);
      FileBuffer& buf = *(esmFiles[i]);
      buf.setPosition(4);
      unsigned int  tes4Size = buf.readUInt32Fast();
      buf.setPosition(recordHdrSize);
      size_t  endPos = size_t(recordHdrSize) + tes4Size;
      if (endPos > buf.size())
        endPos = buf.size();
      size_t  masterCnt = 0;
      // the file's own form version (the member esmVersion is the LAST
      // file's); Oblivion's 20-byte header carries none
      unsigned int  fileFormVersion = 0U;
      if (recordHdrSize >= 24 && buf.size() >= 24)
        fileFormVersion = FileBuffer::readUInt16Fast(buf.data() + 20);
      ownBeyondMasters[i] = (unsigned char) (fileFormVersion < 0xC0U);
      // light plugin (.esl, or TES4 flag 0x200), Skyrim SE / Fallout 4
      // only: the game numbers it FE + slot in load order among light
      // plugins; WW_ESM_LIGHT_RED=full brings back the full-slot numbering
      if (ownBeyondMasters[i] && recordHdrSize >= 24 && !lightRed &&
          lightFiles.size() < 0x1000)
      {
        const std::string&  b = baseNames[i];
        bool  isLight = (FileBuffer::readUInt32Fast(buf.data() + 8) & 0x200U)
                        != 0U;
        if (b.length() > 4 && b.compare(b.length() - 4, 4, ".esl") == 0)
          isLight = true;
        if (isLight)
        {
          lightTag[i] = 0x80000000U | std::uint32_t(lightFiles.size());
          lightFiles.push_back(std::uint32_t(i));
        }
      }
      while ((buf.getPosition() + 6) <= endPos)
      {
        unsigned int  tag = buf.readUInt32Fast();
        size_t  len = buf.readUInt16Fast();
        size_t  dataPos = buf.getPosition();
        if (dataPos + len > endPos)
          break;
        if (FileBuffer::checkType(tag, "MAST") && len > 0 && masterCnt < 255)
        {
          std::string name(reinterpret_cast< const char * >(buf.getReadPtr()),
                           len);
          while (!name.empty() &&
                 (name.back() == '\0' || name.back() == ' '))
            name.resize(name.length() - 1);
          for (size_t k = 0; k < name.length(); k++)
            name[k] = char(std::tolower((unsigned char) name[k]));
          for (size_t k = 0; k < i; k++)
          {
            if (baseNames[k] == name)
            {
              m[masterCnt] = (lightTag[k] ? lightTag[k] : std::uint32_t(k));
              break;
            }
          }
          masterCnt++;
        }
        buf.setPosition(dataPos + len);
      }
      if (ownBeyondMasters[i])
      {
        for (size_t k = masterCnt; k < 256; k++)
          m[k] = (lightTag[i] ? lightTag[i] : std::uint32_t(i));
      }
      else if (masterCnt < 256)
      {
        m[masterCnt] = std::uint32_t(i);
      }
    }

    size_t  compressedCnt = 0;
    size_t  recordCnt = 0;
    size_t  groupCnt = 0;
    for (size_t i = 0; i < esmFiles.size(); i++)
    {
      FileBuffer& buf = *(esmFiles[i]);
      buf.setPosition(0);
      while (buf.getPosition() < buf.size())
      {
        if ((buf.getPosition() + recordHdrSize) > buf.size())
          throw NifSkopeError("end of input file %s", tmpFileNames[i].c_str());
        unsigned int  recordType = buf.readUInt32Fast();
        unsigned int  recordSize = buf.readUInt32Fast();
        unsigned int  flags = buf.readUInt32Fast();
        unsigned int  formID = buf.readUInt32Fast();
        std::uint32_t n = std::uint32_t(formID);
        // skip version control info
        buf.setPosition(buf.getPosition() + (recordHdrSize - 16));
        if (FileBuffer::checkType(recordType, "GRUP"))
        {
          if (recordSize < recordHdrSize ||
              (buf.getPosition() + (recordSize - recordHdrSize)) > buf.size())
          {
            throw NifSkopeError("%s: invalid group size",
                                tmpFileNames[i].c_str());
          }
          n = std::uint32_t(0x80000000U | groupCnt);
          groupCnt++;
        }
        else
        {
          // any top byte is a legal file index under the game's rule (the
          // map above sends one beyond the masters to this file)
          if (!ownBeyondMasters[i] &&
              formID > 0x0FFFFFFFU && ((formID + 0x03000000U) & 0xFE000000U))
          {
            throw NifSkopeError("%s: invalid form ID",
                                tmpFileNames[i].c_str());
          }
          if ((recordSize < 10 && (flags & 0x00040000) != 0) ||
              (buf.getPosition() + recordSize) > buf.size())
          {
            throw NifSkopeError("%s: invalid record size",
                                tmpFileNames[i].c_str());
          }
          recordCnt++;
          if (flags & 0x00040000)
            compressedCnt++;
          buf.setPosition(buf.getPosition() + recordSize);
          // size pluginMap ranges in the same mapped ID space loadRecords
          // will insert into
          n = remapESMFormID(n, masterMaps[i].data());
        }
        std::uint32_t *p = pluginMap + (((n >> 24) & 0xFFU) * 3U);
        p[0] = std::min(p[0], n);
        p[1] = std::max(p[1], n);
      }
    }
    size_t  formIDMapSize = 0;
    for (size_t i = 0; i < 0x0300; i = i + 3)
    {
      if (pluginMap[i] <= pluginMap[i + 1])
      {
        pluginMap[i + 2] = std::uint32_t(formIDMapSize - pluginMap[i]);
        formIDMapSize = formIDMapSize + size_t(pluginMap[i + 1]) + 1 - size_t(pluginMap[i]);
      }
    }
    formIDMap = new std::uint32_t[formIDMapSize];
    memsetUInt32(formIDMap, 0xFFFFFFFFU, formIDMapSize);
    recordBuf = new ESMRecord[recordCnt + groupCnt];
    if (compressedCnt)
    {
      if (!enableZLibCache)
        compressedCnt = 1;
      zlibBuf.reserve(compressedCnt);
      zlibBuf.emplace_back();
    }

    groupCnt = 0;
    for (size_t i = 0; i < esmFiles.size(); i++)
    {
      FileBuffer& buf = *(esmFiles[i]);
      buf.setPosition(0);
      unsigned int  n = loadRecords(groupCnt, buf, buf.size(), 0U,
                                    masterMaps[i].data(), (unsigned int) i);
      ESMRecord *r = findRecord(0U);
      if (n != 0U && r && r->next != n)
      {
        while (r->next)
          r = findRecord(r->next);
        r->next = n;
      }
    }
  }
  catch (...)
  {
    for (size_t i = 0; i < esmFiles.size(); i++)
    {
      if (esmFiles[i])
        delete esmFiles[i];
    }
    delete[] recordBuf;
    delete[] formIDMap;
    delete[] pluginMap;
    throw;
  }
}

ESMFile::~ESMFile()
{
  for (size_t i = 0; i < esmFiles.size(); i++)
  {
    if (esmFiles[i])
      delete esmFiles[i];
  }
  delete[] recordBuf;
  delete[] formIDMap;
  delete[] pluginMap;
}

const ESMFile::ESMRecord& ESMFile::getRecord(unsigned int formID) const
{
  const ESMRecord *r = findRecord(formID);
  if (!r)
    errorMessage("invalid form ID");
  return *r;
}

ESMFile::ESMField::ESMField(ESMFile& f, const ESMRecord& r)
  : FileBuffer(),
    type(0),
    dataRemaining(0)
{
  if (r.type == 0x50555247)             // "GRUP"
    return;
  if (r.flags & 0x00040000)             // compressed record
    fileBuf = f.uncompressRecord(*(f.findRecord(r.formID)));
  else
    fileBuf = r.fileData;
  fileBufSize = f.recordHdrSize;
  filePos = 4;
  dataRemaining = readUInt32Fast();
}

ESMFile::ESMField::ESMField(ESMFile& f, unsigned int formID)
  : FileBuffer(),
    type(0),
    dataRemaining(0)
{
  const ESMRecord *r = f.findRecord(formID);
  if (!r)
    errorMessage("invalid form ID");
  if (r->type == 0x50555247)            // "GRUP"
    return;
  if (r->flags & 0x00040000)            // compressed record
    fileBuf = f.uncompressRecord(*(const_cast< ESMRecord * >(r)));
  else
    fileBuf = r->fileData;
  fileBufSize = f.recordHdrSize;
  filePos = 4;
  dataRemaining = readUInt32Fast();
}

ESMFile::ESMField::ESMField(const ESMRecord& r, const ESMFile& f)
  : FileBuffer(r.fileData, f.recordHdrSize, 8),
    type(0),
    dataRemaining(FileBuffer::readUInt32Fast(r.fileData + 4))
{
  if (r.type == 0x50555247 || (r.flags & 0x00040000)) [[unlikely]]
  {
    // "GRUP" or compressed record
    dataRemaining = 0;
  }
}

bool ESMFile::ESMField::next()
{
  fileBuf = fileBuf + fileBufSize;
  fileBufSize = dataRemaining;
  filePos = 0;
  if (!dataRemaining)
    return false;
  if (dataRemaining < 6)
    errorMessage("end of record data");
  type = readUInt32Fast();
  size_t  n = readUInt16Fast();
  if (type == 0x58585858) [[unlikely]]          // "XXXX"
  {
    if (n == 4) [[likely]]
    {
      if (dataRemaining < 16)
        errorMessage("end of record data");
      n = readUInt32Fast();
      type = readUInt32Fast();
      (void) readUInt16Fast();
    }
  }
  if ((filePos + n) > dataRemaining)
    errorMessage("end of record data");
  dataRemaining = dataRemaining - (unsigned int) (filePos + n);
  fileBuf = fileBuf + filePos;
  fileBufSize = n;
  filePos = 0;
  return true;
}

ESMFile::CDBRecord::CDBRecord(ESMField& f)
  : FileBuffer(f.data(), f.size(), 0),
    stringTableSize(0U),
    stringTable(nullptr)
{
  if (f.size() >= 16) [[likely]]
  {
    dataRemaining = (unsigned int) (f.size() - 16);
    type = FileBuffer::readUInt32Fast(f.data());
    fileBuf = f.data() + 8;
    fileBufSize = FileBuffer::readUInt32Fast(f.data() + 4);
    if (type == 0x48544542U && fileBufSize == 8)        // "BETH"
    {
      if (FileBuffer::readUInt32Fast(f.data() + 8) == 4U) [[likely]]
      {
        recordsRemaining = FileBuffer::readUInt32Fast(f.data() + 12);
        recordsRemaining -= (unsigned int) (recordsRemaining > 0U);
        return;
      }
    }
  }
  fileBufSize = 0;
  type = 0U;
  recordsRemaining = 0U;
  dataRemaining = 0U;
}

bool ESMFile::CDBRecord::next()
{
  fileBuf = fileBuf + fileBufSize;
  fileBufSize = dataRemaining;
  filePos = 0;
  if (!recordsRemaining)
    return false;
  recordsRemaining--;
  if (dataRemaining < 8U)
    errorMessage("unexpected end of CDB data");
  type = readUInt32Fast();
  size_t  n = readUInt32Fast();
  if (n > (dataRemaining - 8U))
    errorMessage("unexpected end of CDB data");
  dataRemaining = dataRemaining - (unsigned int) (n + 8);
  fileBuf = fileBuf + 8;
  fileBufSize = n;
  filePos = 0;
  if (type == 0x54525453U) [[unlikely]]         // "STRT"
  {
    for ( ; n > 0; n--)
    {
      if (!fileBuf[n - 1])
      {
        stringTableSize = (unsigned int) n;
        stringTable = reinterpret_cast< const char * >(fileBuf);
        break;
      }
    }
  }
  return true;
}

unsigned short ESMFile::getRecordTimestamp(unsigned int formID) const
{
  const ESMRecord *r = findRecord(formID);
  if (!r)
    errorMessage("invalid form ID");
  const unsigned char *p = r->fileData;
  return (((unsigned short) p[17] << 8) | p[16]);
}

unsigned short ESMFile::getRecordUserID(unsigned int formID) const
{
  const ESMRecord *r = findRecord(formID);
  if (!r)
    errorMessage("invalid form ID");
  const unsigned char *p = r->fileData;
  return (((unsigned short) p[19] << 8) | p[18]);
}

void ESMFile::getVersionControlInfo(ESMVCInfo& f, const ESMRecord& r) const
{
  unsigned int  tmp = ((unsigned int) r.fileData[17] << 8) | r.fileData[16];
  f.day = tmp & 0x1F;
  if (esmVersion < 0x80)
  {
    // Oblivion, Fallout 3, New Vegas, Skyrim
    f.month = (tmp >> 8) + 11;
    f.year = 2002U + (f.month / 12U);
    f.month = (f.month % 12U) + 1;
    if (f.year == 2003 && esmVersion != 0x00)
      f.year = 2011;
  }
  else
  {
    // Fallout 4, 76
    f.month = (tmp >> 5) & 0x0F;
    f.year = 2000U + (tmp >> 9);
  }
  f.userID1 = r.fileData[18];
  f.userID2 = r.fileData[19];
  if (f.userID2 != 0 && (esmVersion >= 0xC0 && tmp >= 0x26C0))  // June 2019
  {
    // Fallout 76 uses 16-bit user IDs since mid-2019
    f.userID1 = f.userID1 | (f.userID2 << 8);
    f.userID2 = 0;
  }
  if (!esmVersion)
  {
    f.formVersion = 0;
    f.vcInfo2 = 0;
  }
  else
  {
    f.formVersion = ((unsigned int) r.fileData[21] << 8) | r.fileData[20];
    f.vcInfo2 = ((unsigned int) r.fileData[23] << 8) | r.fileData[22];
  }
}


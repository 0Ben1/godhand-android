#include "GodHandIsoModel.h"
#include "GodlyHandManAssetsData.h"
#include "SummonerAssetsData.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace pcsx2gs
{
    namespace
    {
        constexpr uint32_t kIsoBlock = 2048u;
        constexpr uint64_t kIsoPvdOffset = 0x8000ull;

        inline uint16_t ReadU16LE(const uint8_t *p)
        {
            uint16_t v = 0;
            std::memcpy(&v, p, 2);
            return v;
        }
        inline int16_t ReadI16LE(const uint8_t *p)
        {
            int16_t v = 0;
            std::memcpy(&v, p, 2);
            return v;
        }
        inline uint32_t ReadU32LE(const uint8_t *p)
        {
            uint32_t v = 0;
            std::memcpy(&v, p, 4);
            return v;
        }
        inline int32_t ReadI32LE(const uint8_t *p)
        {
            int32_t v = 0;
            std::memcpy(&v, p, 4);
            return v;
        }
        inline float ReadF32LE(const uint8_t *p)
        {
            float v = 0.0f;
            std::memcpy(&v, p, 4);
            return v;
        }
        inline void WriteU16LE(uint8_t *p, uint16_t v) { std::memcpy(p, &v, 2); }
        inline void WriteI16LE(uint8_t *p, int16_t v) { std::memcpy(p, &v, 2); }
        inline void WriteU32LE(uint8_t *p, uint32_t v) { std::memcpy(p, &v, 4); }
        inline void WriteI32LE(uint8_t *p, int32_t v) { std::memcpy(p, &v, 4); }
        inline void WriteF32LE(uint8_t *p, float v) { std::memcpy(p, &v, 4); }

        inline size_t AlignUp(size_t v, size_t a) { return (v + a - 1u) & ~(a - 1u); }

        std::string ToLowerAscii(std::string s)
        {
            for (char &c : s)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        std::string CleanAscii(const uint8_t *p, size_t n)
        {
            std::string out;
            out.reserve(n);
            for (size_t i = 0; i < n; ++i)
            {
                if (p[i] == 0)
                    break;
                if (p[i] >= 0x20 && p[i] < 0x7f)
                    out.push_back(static_cast<char>(p[i]));
            }
            return out;
        }

        bool FileReadAt(FILE *fp, uint64_t offset, void *dst, size_t len)
        {
            if (!fp || len == 0)
                return true;
            if (fseeko(fp, static_cast<off_t>(offset), SEEK_SET) != 0)
                return false;
            return std::fread(dst, 1, len, fp) == len;
        }

        // ------------------------------------------------------------------
        // ISO9660 + _DATA.AFS + GODHAND.FST Index
        // ------------------------------------------------------------------
        struct IsoFileEntry
        {
            std::string name;
            uint32_t lba = 0;
            uint32_t size = 0;
        };

        struct IsoArchiveIndex
        {
            bool valid = false;
            std::string isoPath;
            uint64_t afsBaseOffset = 0;
            std::vector<std::pair<uint32_t, uint32_t>> afsEntries; // (offset, size)
            std::unordered_map<std::string, uint32_t> pathToAfsIdx;
        };

        bool ReadIsoRootFiles(FILE *fp, std::vector<IsoFileEntry> &out)
        {
            out.clear();
            uint8_t pvd[kIsoBlock];
            if (!FileReadAt(fp, kIsoPvdOffset, pvd, sizeof(pvd)))
                return false;
            if (std::memcmp(pvd + 1, "CD001", 5) != 0)
                return false;
            const uint32_t rootLba = ReadU32LE(pvd + 156 + 2);
            const uint32_t rootSize = ReadU32LE(pvd + 156 + 10);
            if (rootLba == 0 || rootSize == 0 || rootSize > 4u * 1024u * 1024u)
                return false;

            std::vector<uint8_t> dirBuf(rootSize);
            if (!FileReadAt(fp, static_cast<uint64_t>(rootLba) * kIsoBlock, dirBuf.data(), rootSize))
                return false;

            size_t pos = 0;
            while (pos < rootSize)
            {
                const uint8_t recLen = dirBuf[pos];
                if (recLen == 0)
                {
                    const size_t nextBlock = ((pos / kIsoBlock) + 1u) * kIsoBlock;
                    if (nextBlock >= rootSize)
                        break;
                    pos = nextBlock;
                    continue;
                }
                if (pos + recLen > rootSize || recLen < 34u)
                    break;
                const uint8_t nameLen = dirBuf[pos + 32];
                if (33u + nameLen <= recLen && nameLen > 0)
                {
                    IsoFileEntry e{};
                    e.lba = ReadU32LE(dirBuf.data() + pos + 2);
                    e.size = ReadU32LE(dirBuf.data() + pos + 10);
                    e.name = CleanAscii(dirBuf.data() + pos + 33, nameLen);
                    out.push_back(std::move(e));
                }
                pos += recLen;
            }
            return !out.empty();
        }

        void WalkFstDir(const uint8_t *fst, size_t fstSize, uint32_t strBase, uint32_t entBase,
                        uint32_t subByteOff, const std::string &prefix, int depth,
                        std::unordered_map<std::string, uint32_t> &out)
        {
            if (depth > 16)
                return;
            size_t relOff = subByteOff;
            while (true)
            {
                const size_t off = static_cast<size_t>(entBase) + relOff;
                if (off + 12u > fstSize)
                    break;
                const uint8_t type = fst[off];
                const uint32_t strOff = ReadU32LE(fst + off + 4);
                const uint32_t val = ReadU32LE(fst + off + 8);
                if (type == 3u)
                    break;
                std::string name;
                if (static_cast<size_t>(strBase) + strOff < fstSize)
                {
                    const char *s = reinterpret_cast<const char *>(fst + strBase + strOff);
                    size_t maxLen = fstSize - (static_cast<size_t>(strBase) + strOff);
                    size_t n = 0;
                    while (n < maxLen && s[n] != '\0')
                        ++n;
                    name.assign(s, n);
                }
                const std::string full = prefix.empty() ? name : (prefix + "/" + name);
                if (type == 1u)
                {
                    WalkFstDir(fst, fstSize, strBase, entBase, val, full, depth + 1, out);
                }
                else if (type == 2u)
                {
                    out[ToLowerAscii(full)] = val;
                }
                relOff += 12u;
            }
        }

        bool BuildIsoArchiveIndex(const std::string &isoPath, IsoArchiveIndex &idx)
        {
            idx = IsoArchiveIndex{};
            idx.isoPath = isoPath;
            FILE *fp = std::fopen(isoPath.c_str(), "rb");
            if (!fp)
                return false;

            std::vector<IsoFileEntry> rootFiles;
            if (!ReadIsoRootFiles(fp, rootFiles))
            {
                std::fclose(fp);
                return false;
            }

            IsoFileEntry afsFile{}, fstFile{};
            bool hasAfs = false, hasFst = false;
            for (const auto &e : rootFiles)
            {
                const std::string low = ToLowerAscii(e.name);
                if (low.rfind("_data.afs", 0) == 0)
                {
                    afsFile = e;
                    hasAfs = true;
                }
                else if (low.rfind("godhand.fst", 0) == 0)
                {
                    fstFile = e;
                    hasFst = true;
                }
            }
            if (!hasAfs || !hasFst || fstFile.size < 16u || fstFile.size > 4u * 1024u * 1024u)
            {
                std::fclose(fp);
                return false;
            }

            idx.afsBaseOffset = static_cast<uint64_t>(afsFile.lba) * kIsoBlock;
            uint8_t afsHdr[8];
            if (!FileReadAt(fp, idx.afsBaseOffset, afsHdr, 8u) || std::memcmp(afsHdr, "AFS\0", 4) != 0)
            {
                std::fclose(fp);
                return false;
            }
            const uint32_t afsCount = ReadU32LE(afsHdr + 4);
            if (afsCount == 0 || afsCount > 16384u)
            {
                std::fclose(fp);
                return false;
            }
            std::vector<uint8_t> toc(static_cast<size_t>(afsCount) * 8u);
            if (!FileReadAt(fp, idx.afsBaseOffset + 8u, toc.data(), toc.size()))
            {
                std::fclose(fp);
                return false;
            }
            idx.afsEntries.resize(afsCount);
            for (uint32_t i = 0; i < afsCount; ++i)
            {
                idx.afsEntries[i] = {ReadU32LE(toc.data() + i * 8u), ReadU32LE(toc.data() + i * 8u + 4u)};
            }

            std::vector<uint8_t> fstBuf(fstFile.size);
            if (!FileReadAt(fp, static_cast<uint64_t>(fstFile.lba) * kIsoBlock, fstBuf.data(), fstBuf.size()))
            {
                std::fclose(fp);
                return false;
            }
            std::fclose(fp);

            if (std::memcmp(fstBuf.data(), "FST\0", 4) != 0)
                return false;
            const uint32_t strOff = ReadU32LE(fstBuf.data() + 8);
            const uint32_t entOff = ReadU32LE(fstBuf.data() + 12);
            if (strOff >= fstBuf.size() || entOff >= fstBuf.size())
                return false;

            WalkFstDir(fstBuf.data(), fstBuf.size(), strOff, entOff, 0u, "", 0, idx.pathToAfsIdx);
            idx.valid = !idx.pathToAfsIdx.empty();
            return idx.valid;
        }

        bool ReadAfsBlob(const IsoArchiveIndex &idx, const std::string &path, std::vector<uint8_t> &out)
        {
            out.clear();
            auto it = idx.pathToAfsIdx.find(ToLowerAscii(path));
            if (it == idx.pathToAfsIdx.end())
                return false;
            const uint32_t afsIdx = it->second;
            if (afsIdx >= idx.afsEntries.size())
                return false;
            const uint32_t relOff = idx.afsEntries[afsIdx].first;
            const uint32_t size = idx.afsEntries[afsIdx].second;
            if (size == 0 || size > 32u * 1024u * 1024u)
                return false;
            FILE *fp = std::fopen(idx.isoPath.c_str(), "rb");
            if (!fp)
                return false;
            out.resize(size);
            const bool ok = FileReadAt(fp, idx.afsBaseOffset + relOff, out.data(), size);
            std::fclose(fp);
            if (!ok)
                out.clear();
            return ok;
        }

        // ------------------------------------------------------------------
        // God Hand DAT Archive Slice Helper
        // ------------------------------------------------------------------
        struct DatSlice
        {
            uint32_t offset = 0;
            uint32_t size = 0;
            std::string ext;
        };

        bool GetDatSlice(const std::vector<uint8_t> &dat, uint32_t slot, DatSlice &out)
        {
            out = DatSlice{};
            if (dat.size() < 16u)
                return false;
            const uint32_t count = ReadU32LE(dat.data());
            if (count == 0 || count > 16384u || slot >= count)
                return false;
            const size_t extBase = 4u + static_cast<size_t>(count) * 4u;
            if (extBase + static_cast<size_t>(count) * 4u > dat.size())
                return false;

            const uint32_t off = ReadU32LE(dat.data() + 4u + slot * 4u);
            if (off == 0 || off >= dat.size())
                return false;

            uint32_t end = static_cast<uint32_t>(dat.size());
            for (uint32_t i = slot + 1u; i < count; ++i)
            {
                const uint32_t nxt = ReadU32LE(dat.data() + 4u + i * 4u);
                if (nxt > off && nxt < end)
                {
                    end = nxt;
                    break;
                }
            }
            if (end <= off)
                return false;
            out.offset = off;
            out.size = end - off;
            out.ext = CleanAscii(dat.data() + extBase + slot * 4u, 4u);
            return true;
        }

        // ------------------------------------------------------------------
        // Native SCR/MDB Normalization:
        //   1. Strips *_mip LOD meshes so high-detail mesh renders cleanly
        //      without double-drawing low-poly LODs.
        //   2. Remaps any extra bones (e.g. Red Demon bones 29..35) onto
        //      their zero-offset parent bones in 0..26.
        //   3. Normalizes every node's MDB bone table to exactly 32 bones
        //      matching pl00's skeleton so live mid-game hot-swap never needs
        //      to reallocate cParts (0 dangling pointers!).
        // ------------------------------------------------------------------
        struct BoneDef
        {
            float x = 0.0f, y = 0.0f, z = 0.0f;
            int16_t child = -1;
            int16_t parent = -1;
        };

        bool ExtractPl00Bones(const std::vector<uint8_t> &pl00Dat, std::vector<BoneDef> &outBones)
        {
            outBones.clear();
            DatSlice md{};
            if (!GetDatSlice(pl00Dat, 1u, md) || md.size < 0x30u)
                return false;
            const uint8_t *scr = pl00Dat.data() + md.offset;
            if (std::memcmp(scr, "scr\0", 4) != 0)
                return false;
            const uint32_t n0Off = ReadU32LE(scr + 0x10);
            if (n0Off + 0x70u > md.size)
                return false;
            const int32_t mRel = ReadI32LE(scr + n0Off);
            const int64_t mOff = static_cast<int64_t>(n0Off) + mRel;
            if (mOff < 0 || static_cast<size_t>(mOff) + 0x20u > md.size)
                return false;
            const uint8_t *mdb = scr + mOff;
            if (std::memcmp(mdb, "mdb\0", 4) != 0)
                return false;
            const uint32_t boneRel = ReadU32LE(mdb + 4);
            const uint16_t boneCnt = ReadU16LE(mdb + 8);
            if (boneCnt < 29u || boneCnt > 64u || static_cast<size_t>(mOff) + boneRel + boneCnt * 16u > md.size)
                return false;
            outBones.resize(boneCnt);
            for (uint16_t i = 0; i < boneCnt; ++i)
            {
                const uint8_t *bp = mdb + boneRel + i * 16u;
                outBones[i].x = ReadF32LE(bp + 0);
                outBones[i].y = ReadF32LE(bp + 4);
                outBones[i].z = ReadF32LE(bp + 8);
                outBones[i].child = ReadI16LE(bp + 12);
                outBones[i].parent = ReadI16LE(bp + 14);
            }
            return true;
        }

        // Computes vertex Y bounds across an MDB and optionally remaps extra bones (>= 29)
        // onto their parent bone inside 0..28, while normalizing boneTotal to 32.
        bool NormalizeSingleMdb(const uint8_t *srcMdb, size_t maxAvail,
                                const std::vector<BoneDef> &pl00Bones,
                                const int *boneRemap36,
                                std::vector<uint8_t> &outMdb,
                                float &ioMinY, float &ioMaxY)
        {
            outMdb.clear();
            if (maxAvail < 0x30u || std::memcmp(srcMdb, "mdb\0", 4) != 0)
                return false;
            const uint32_t boneRel = ReadU32LE(srcMdb + 4);
            const uint16_t oldBoneCnt = ReadU16LE(srcMdb + 8);
            const uint16_t vbTotal = ReadU16LE(srcMdb + 10);
            const uint16_t mdbFlag = ReadU16LE(srcMdb + 0x1e);
            if (vbTotal == 0 || vbTotal > 128u || mdbFlag == 0u)
                return false;
            if (0x20u + static_cast<size_t>(vbTotal) * 4u > maxAvail)
                return false;
            if (boneRel + static_cast<size_t>(oldBoneCnt) * 16u > maxAvail)
                return false;

            // Compute exact end of this MDB by walking all submeshes.
            size_t firstVb = maxAvail;
            size_t mdbEnd = boneRel + static_cast<size_t>(oldBoneCnt) * 16u;
            for (uint16_t si = 0; si < vbTotal; ++si)
            {
                const uint32_t vbRel = ReadU32LE(srcMdb + 0x20u + si * 4u);
                if (vbRel + 0x20u > maxAvail)
                    return false;
                if (vbRel < firstVb)
                    firstVb = vbRel;
                const uint8_t *vh = srcMdb + vbRel;
                const uint32_t posOff = ReadU32LE(vh + 0);
                const uint32_t normOff = ReadU32LE(vh + 4);
                const uint32_t uvOff = ReadU32LE(vh + 8);
                const uint32_t colOff = ReadU32LE(vh + 12);
                const uint32_t weiOff = ReadU32LE(vh + 16);
                const uint16_t vCnt = ReadU16LE(vh + 20);
                size_t subEnd = vbRel + 0x20u;
                if (posOff)
                    subEnd = std::max(subEnd, static_cast<size_t>(vbRel) + posOff + static_cast<size_t>(vCnt) * 16u);
                if (normOff)
                    subEnd = std::max(subEnd, static_cast<size_t>(vbRel) + normOff + static_cast<size_t>(vCnt) * 4u);
                if (uvOff)
                    subEnd = std::max(subEnd, static_cast<size_t>(vbRel) + uvOff + static_cast<size_t>(vCnt) * 4u);
                if (colOff)
                    subEnd = std::max(subEnd, static_cast<size_t>(vbRel) + colOff + static_cast<size_t>(vCnt) * 4u);
                if (weiOff)
                    subEnd = std::max(subEnd, static_cast<size_t>(vbRel) + weiOff + static_cast<size_t>(vCnt) * 8u);
                subEnd = AlignUp(subEnd, 16u);
                if (subEnd > maxAvail)
                    return false;
                if (subEnd > mdbEnd)
                    mdbEnd = subEnd;
            }
            if (firstVb < boneRel + static_cast<size_t>(oldBoneCnt) * 16u)
                return false;

            const uint16_t targetBones = 32u;
            const size_t newFirstVb = AlignUp(boneRel + static_cast<size_t>(targetBones) * 16u, 16u);
            const int64_t vbDelta = static_cast<int64_t>(newFirstVb) - static_cast<int64_t>(firstVb);
            const size_t tailSize = mdbEnd - firstVb;
            outMdb.assign(AlignUp(newFirstVb + tailSize, 16u), 0u);

            // Copy MDB header + submesh offset table (before bone table)
            std::memcpy(outMdb.data(), srcMdb, boneRel);
            WriteU16LE(outMdb.data() + 8, targetBones);

            // Write 32 normalized bones (preserving 0..min(old,29) and padding 29..31 from pl00)
            for (uint16_t b = 0; b < targetBones; ++b)
            {
                uint8_t *dstB = outMdb.data() + boneRel + b * 16u;
                if (b < oldBoneCnt && b < 29u)
                {
                    std::memcpy(dstB, srcMdb + boneRel + b * 16u, 16u);
                }
                else if (b < pl00Bones.size())
                {
                    WriteF32LE(dstB + 0, pl00Bones[b].x);
                    WriteF32LE(dstB + 4, pl00Bones[b].y);
                    WriteF32LE(dstB + 8, pl00Bones[b].z);
                    WriteI16LE(dstB + 12, pl00Bones[b].child);
                    WriteI16LE(dstB + 14, pl00Bones[b].parent);
                }
                else
                {
                    WriteI16LE(dstB + 12, -1);
                    WriteI16LE(dstB + 14, 4);
                }
            }

            // Copy submesh data & shift vbRelOff entries
            std::memcpy(outMdb.data() + newFirstVb, srcMdb + firstVb, tailSize);
            for (uint16_t si = 0; si < vbTotal; ++si)
            {
                const uint32_t oldRel = ReadU32LE(srcMdb + 0x20u + si * 4u);
                const uint32_t newRel = static_cast<uint32_t>(static_cast<int64_t>(oldRel) + vbDelta);
                WriteU32LE(outMdb.data() + 0x20u + si * 4u, newRel);

                uint8_t *vh = outMdb.data() + newRel;
                const uint32_t posOff = ReadU32LE(vh + 0);
                const uint32_t weiOff = ReadU32LE(vh + 16);
                const uint16_t vCnt = ReadU16LE(vh + 20);

                // Measure Y bounds
                if (posOff)
                {
                    const uint8_t *vp = vh + posOff;
                    for (uint16_t k = 0; k < vCnt; ++k)
                    {
                        const float y = ReadF32LE(vp + k * 16u + 4u);
                        if (std::isfinite(y))
                        {
                            ioMinY = std::min(ioMinY, y);
                            ioMaxY = std::max(ioMaxY, y);
                        }
                    }
                }
                // Remap extra bone indices (Red Demon b29..35 -> zero-offset parents)
                if (boneRemap36 && weiOff)
                {
                    uint8_t *wp = vh + weiOff;
                    for (uint16_t k = 0; k < vCnt; ++k)
                    {
                        uint8_t *e = wp + k * 8u;
                        for (int j = 0; j < 3; ++j)
                        {
                            if (e[4 + j] > 0)
                            {
                                const int bIdx = static_cast<int>((e[1 + j] + 1u) / 4u);
                                if (bIdx >= 29 && bIdx < 36)
                                {
                                    const int remapped = boneRemap36[bIdx];
                                    e[1 + j] = static_cast<uint8_t>(remapped * 4);
                                }
                            }
                        }
                    }
                }
            }
            return true;
        }

        bool BuildNormalizedDemonScr(const std::vector<uint8_t> &dat, uint32_t mdSlot,
                                     const std::vector<BoneDef> &pl00Bones,
                                     const int *boneRemap36,
                                     std::vector<uint8_t> &outScr,
                                     int &outNodeCount,
                                     float &outMinY, float &outMaxY)
        {
            outScr.clear();
            outNodeCount = 0;
            outMinY = 1e9f;
            outMaxY = -1e9f;

            DatSlice slice{};
            if (!GetDatSlice(dat, mdSlot, slice) || slice.size < 0x30u)
                return false;
            const uint8_t *src = dat.data() + slice.offset;
            if (std::memcmp(src, "scr\0", 4) != 0)
                return false;

            const uint16_t srcNodes = ReadU16LE(src + 8);
            if (srcNodes == 0 || srcNodes > 64u)
                return false;

            struct KeptNode
            {
                std::array<uint8_t, 0x70> hdr{};
                std::vector<uint8_t> mdb;
            };
            std::vector<KeptNode> kept;

            for (uint16_t i = 0; i < srcNodes; ++i)
            {
                const uint32_t nOff = ReadU32LE(src + 0x10u + i * 4u);
                if (nOff + 0x70u > slice.size)
                    continue;
                const std::string name = CleanAscii(src + nOff + 8, 8);
                // Strip *_mip LOD nodes so high-detail geometry always renders cleanly
                if (name.find("_mip") != std::string::npos)
                    continue;
                const int32_t mRel = ReadI32LE(src + nOff);
                const int64_t mOff = static_cast<int64_t>(nOff) + mRel;
                if (mOff < 0 || static_cast<size_t>(mOff) + 0x30u > slice.size)
                    continue;

                KeptNode kn{};
                std::memcpy(kn.hdr.data(), src + nOff, 0x70u);
                // Clear bit 24 (mip flag) if ever present; keep flags clean
                uint32_t flags = ReadU32LE(kn.hdr.data() + 0x34);
                flags &= ~0x01000000u;
                WriteU32LE(kn.hdr.data() + 0x34, flags);

                if (!NormalizeSingleMdb(src + mOff, slice.size - static_cast<size_t>(mOff),
                                        pl00Bones, boneRemap36, kn.mdb, outMinY, outMaxY))
                {
                    return false;
                }
                kept.push_back(std::move(kn));
            }
            if (kept.empty())
                return false;

            // Assemble new SCR binary:
            //   [0x00..hdrEnd): "scr\0", u32 3, u16 nodeCount, u16 0, u32 0, u32 nodeOffs[nodeCount]
            //   [mdbStart..nodesStart): 16-byte aligned MDBs
            //   [nodesStart..total): 0x70-byte node headers with signed mdbRel = mdbOff - nodeOff
            const size_t hdrSize = AlignUp(0x10u + kept.size() * 4u, 16u);
            std::vector<size_t> mdbOffs(kept.size(), 0u);
            size_t cursor = hdrSize;
            for (size_t i = 0; i < kept.size(); ++i)
            {
                cursor = AlignUp(cursor, 16u);
                mdbOffs[i] = cursor;
                cursor += kept[i].mdb.size();
            }
            cursor = AlignUp(cursor, 16u);
            const size_t nodesStart = cursor;
            const size_t totalSize = AlignUp(nodesStart + kept.size() * 0x70u, 64u);

            outScr.assign(totalSize, 0u);
            std::memcpy(outScr.data(), "scr\0", 4);
            WriteU32LE(outScr.data() + 4, 3u);
            WriteU16LE(outScr.data() + 8, static_cast<uint16_t>(kept.size()));

            for (size_t i = 0; i < kept.size(); ++i)
            {
                const size_t nodeOff = nodesStart + i * 0x70u;
                WriteU32LE(outScr.data() + 0x10u + i * 4u, static_cast<uint32_t>(nodeOff));
                std::memcpy(outScr.data() + mdbOffs[i], kept[i].mdb.data(), kept[i].mdb.size());

                std::array<uint8_t, 0x70> hdr = kept[i].hdr;
                const int32_t mdbRel = static_cast<int32_t>(mdbOffs[i]) - static_cast<int32_t>(nodeOff);
                WriteI32LE(hdr.data() + 0, mdbRel);
                std::memcpy(outScr.data() + nodeOff, hdr.data(), 0x70u);
            }

            outNodeCount = static_cast<int>(kept.size());
            if (!std::isfinite(outMinY) || outMinY > 1e8f)
                outMinY = 0.0f;
            if (!std::isfinite(outMaxY) || outMaxY < -1e8f)
                outMaxY = 1.78f;
            return true;
        }

        // ------------------------------------------------------------------
        // Native PS2 Stickman Generator (100% Native TM3 + SCR/MDB!)
        //   - Clones pl00.dat[0]'s smallest real TIM3 (64x32, 1152 bytes)
        //     and fills its 16-color CLUT with pure white (0x80,0x80,0x80,0x80)
        //     and all pixel indices with 0 -> guaranteed valid GS VRAM upload!
        //   - Builds a sleek, well-proportioned 3D Stickman mesh skinned
        //     natively onto pl00's exact 32-bone skeleton with outward unit
        //     normals, proper ADC triangle strips, and per-part vertex colors.
        //   - Feet planted flush at y = 0.000m, head top at y = 1.82m.
        // ------------------------------------------------------------------
        bool BuildWhiteSolidTm3(const std::vector<uint8_t> &pl00Dat, std::vector<uint8_t> &outTm3)
        {
            outTm3.clear();
            DatSlice tm3Slice{};
            if (!GetDatSlice(pl00Dat, 0u, tm3Slice) || tm3Slice.size < 0x100u)
                return false;
            const uint8_t *src = pl00Dat.data() + tm3Slice.offset;
            if (std::memcmp(src, "TM3\0", 4) != 0)
                return false;
            const uint32_t count = ReadU32LE(src + 4);
            if (count == 0 || count > 64u)
                return false;

            // Pick the smallest 4bpp TIM3 entry in pl00 TM3 (index 8 or 9 is 64x32, 1152 bytes)
            uint32_t bestIdx = 0;
            uint32_t bestSize = 0xffffffffu;
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t eOff = ReadU32LE(src + 0x10u + i * 4u);
                const uint32_t nextOff = (i + 1u < count) ? ReadU32LE(src + 0x10u + (i + 1u) * 4u) : tm3Slice.size;
                if (eOff < nextOff && nextOff <= tm3Slice.size && std::memcmp(src + eOff, "TIM3", 4) == 0)
                {
                    const uint32_t sz = nextOff - eOff;
                    if (sz < bestSize)
                    {
                        bestSize = sz;
                        bestIdx = i;
                    }
                }
            }
            if (bestSize == 0xffffffffu || bestSize < 0x80u)
                return false;

            const uint32_t srcEntryOff = ReadU32LE(src + 0x10u + bestIdx * 4u);
            std::vector<uint8_t> tim3(src + srcEntryOff, src + srcEntryOff + bestSize);

            // TIM3 layout (verified on pl00 TM3[8]):
            //   +0x00: "TIM3", +0x10: totalSize, +0x14: clutSize, +0x18: imgSize, +0x1c: hdrSize (48)
            //   pixel data at +0x10 + hdrSize .. +0x10 + hdrSize + imgSize
            //   CLUT data immediately after pixel data (clutSize bytes of RGBA32)
            const uint32_t clutSz = ReadU32LE(tim3.data() + 0x14);
            const uint32_t imgSz = ReadU32LE(tim3.data() + 0x18);
            const uint16_t hdrSz = ReadU16LE(tim3.data() + 0x1c);
            const size_t imgStart = 0x10u + hdrSz;
            const size_t clutStart = imgStart + imgSz;
            if (clutStart + clutSz > tim3.size())
                return false;

            // Zero all pixel indices (selects CLUT index 0 everywhere)
            std::memset(tim3.data() + imgStart, 0, imgSz);
            // Fill entire CLUT with neutral PS2 white (0x80, 0x80, 0x80, 0x80) so vertex colors tint cleanly!
            std::memset(tim3.data() + clutStart, 0x80, clutSz);

            // Wrap in 1-entry TM3\0 container (64-byte aligned header + entry)
            const size_t entryOff = 0x40u;
            const size_t totalSz = AlignUp(entryOff + tim3.size(), 64u);
            outTm3.assign(totalSz, 0u);
            std::memcpy(outTm3.data(), "TM3\0", 4);
            WriteU32LE(outTm3.data() + 4, 1u);
            WriteU32LE(outTm3.data() + 8, 4u);
            WriteU32LE(outTm3.data() + 12, 0u);
            WriteU32LE(outTm3.data() + 16, static_cast<uint32_t>(entryOff));
            std::memcpy(outTm3.data() + entryOff, tim3.data(), tim3.size());
            return true;
        }

        struct Vec3
        {
            float x = 0.0f, y = 0.0f, z = 0.0f;
        };
        inline Vec3 operator+(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
        inline Vec3 operator-(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
        inline Vec3 operator*(const Vec3 &a, float s) { return {a.x * s, a.y * s, a.z * s}; }
        inline float Dot(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        inline Vec3 Cross(const Vec3 &a, const Vec3 &b)
        {
            return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
        }
        inline Vec3 Norm(const Vec3 &v)
        {
            const float l = std::sqrt(Dot(v, v));
            if (l < 1e-5f)
                return {0.0f, 1.0f, 0.0f};
            return {v.x / l, v.y / l, v.z / l};
        }

        struct StickVtx
        {
            float x, y, z;
            uint32_t adc; // 0x8000=restart strip, 0=CW/normal, 1=CCW/flipped
            float nx, ny, nz;
            uint8_t r, g, b, a;
            uint8_t bone0;
            uint8_t bone1;
            uint8_t w0;
            uint8_t w1;
        };

        void ComputeBindPositions(const std::vector<BoneDef> &bones, std::vector<Vec3> &outPos)
        {
            const size_t n = bones.size();
            outPos.assign(n, {0.0f, 0.0f, 0.0f});
            std::vector<uint8_t> done(n, 0u);
            for (size_t pass = 0; pass < n; ++pass)
            {
                for (size_t i = 0; i < n; ++i)
                {
                    if (done[i])
                        continue;
                    const int p = bones[i].parent;
                    if (p < 0 || static_cast<size_t>(p) >= n || static_cast<size_t>(p) == i)
                    {
                        outPos[i] = {bones[i].x, bones[i].y, bones[i].z};
                        done[i] = 1u;
                    }
                    else if (done[p])
                    {
                        outPos[i] = {outPos[p].x + bones[i].x, outPos[p].y + bones[i].y, outPos[p].z + bones[i].z};
                        done[i] = 1u;
                    }
                }
            }
        }

        void AppendCylinderStrip(std::vector<StickVtx> &verts,
                                 const Vec3 &p0, const Vec3 &p1,
                                 float r0, float r1,
                                 uint8_t bone0, uint8_t bone1,
                                 uint8_t cr, uint8_t cg, uint8_t cb,
                                 int sides = 10)
        {
            Vec3 axis = p1 - p0;
            const float len = std::sqrt(Dot(axis, axis));
            if (len < 1e-4f)
                return;
            axis = axis * (1.0f / len);
            Vec3 ref = (std::fabs(axis.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
            Vec3 u = Norm(Cross(ref, axis));
            // v = Cross(u, axis) so (q0(i), q1(i), q0(i+1)) has outward normal (+axis x (-v) = +u)
            // matching pl00.dat's PS2 VU1 triangle strip CCW (adc=0) / CW (adc=1) winding!
            Vec3 v = Norm(Cross(u, axis));

            // Triangle strip around tube
            constexpr float kTwoPi = 6.28318530718f;
            for (int i = 0; i <= sides; ++i)
            {
                const float ang = (static_cast<float>(i % sides) / static_cast<float>(sides)) * kTwoPi;
                const float cs = std::cos(ang);
                const float sn = std::sin(ang);
                const Vec3 radial = u * cs + v * sn;
                const Vec3 q0 = p0 + radial * r0;
                const Vec3 q1 = p1 + radial * r1;
                const uint32_t adc0 = (i == 0) ? 0x8000u : 0u;
                const uint32_t adc1 = (i == 0) ? 0x8000u : 1u;
                verts.push_back({q0.x, q0.y, q0.z, adc0, radial.x, radial.y, radial.z, cr, cg, cb, 0x80u, bone0, 0, 100, 0});
                verts.push_back({q1.x, q1.y, q1.z, adc1, radial.x, radial.y, radial.z, cr, cg, cb, 0x80u, bone1, 0, 100, 0});
            }
        }

        void AppendSphereStrip(std::vector<StickVtx> &verts,
                               const Vec3 &center, float rx, float ry, float rz,
                               uint8_t bone, uint8_t cr, uint8_t cg, uint8_t cb,
                               int latSegs = 8, int lonSegs = 12)
        {
            constexpr float kPi = 3.14159265359f;
            constexpr float kTwoPi = 6.28318530718f;
            for (int lat = 0; lat < latSegs; ++lat)
            {
                const float t0 = -0.5f * kPi + kPi * (static_cast<float>(lat) / static_cast<float>(latSegs));
                const float t1 = -0.5f * kPi + kPi * (static_cast<float>(lat + 1) / static_cast<float>(latSegs));
                const float c0 = std::cos(t0), s0 = std::sin(t0);
                const float c1 = std::cos(t1), s1 = std::sin(t1);
                for (int lon = 0; lon <= lonSegs; ++lon)
                {
                    const float phi = kTwoPi * (static_cast<float>(lon % lonSegs) / static_cast<float>(lonSegs));
                    const float cp = std::cos(phi), sp = std::sin(phi);
                    const Vec3 n0 = Norm({c0 * cp, s0, c0 * sp});
                    const Vec3 n1 = Norm({c1 * cp, s1, c1 * sp});
                    const Vec3 p0 = {center.x + c0 * cp * rx, center.y + s0 * ry, center.z + c0 * sp * rz};
                    const Vec3 p1 = {center.x + c1 * cp * rx, center.y + s1 * ry, center.z + c1 * sp * rz};
                    const uint32_t adc0 = (lon == 0) ? 0x8000u : 0u;
                    const uint32_t adc1 = (lon == 0) ? 0x8000u : 1u;
                    verts.push_back({p0.x, p0.y, p0.z, adc0, n0.x, n0.y, n0.z, cr, cg, cb, 0x80u, bone, 0, 100, 0});
                    verts.push_back({p1.x, p1.y, p1.z, adc1, n1.x, n1.y, n1.z, cr, cg, cb, 0x80u, bone, 0, 100, 0});
                }
            }
        }

        bool BuildNativeStickmanScr(const std::vector<BoneDef> &pl00Bones,
                                    CharacterModel style,
                                    std::vector<uint8_t> &outScr,
                                    float &outMinY, float &outMaxY)
        {
            outScr.clear();
            if (pl00Bones.size() < 29u)
                return false;

            std::vector<Vec3> bp;
            ComputeBindPositions(pl00Bones, bp);

            // Palette in PS2 0..0x80 vertex color range (0x80 = full bright 1.0)
            uint8_t bodyR = 0x22, bodyG = 0x24, bodyB = 0x2c;
            uint8_t jointR = 0x34, jointG = 0x38, jointB = 0x44;
            uint8_t bandR = 0x80, bandG = 0x16, bandB = 0x16;
            uint8_t eyeR = 0x80, eyeG = 0x80, eyeB = 0x80;
            if (style == CharacterModel::StickmanWhite)
            {
                bodyR = 0x7c; bodyG = 0x7e; bodyB = 0x80;
                jointR = 0x62; jointG = 0x66; jointB = 0x70;
                bandR = 0x80; bandG = 0x18; bandB = 0x18;
                eyeR = 0x18; eyeG = 0x18; eyeB = 0x22;
            }
            else if (style == CharacterModel::StickmanNeon)
            {
                bodyR = 0x14; bodyG = 0x76; bodyB = 0x80;
                jointR = 0x2a; jointG = 0x80; jointB = 0x80;
                bandR = 0x80; bandG = 0x18; bandB = 0x68;
                eyeR = 0x80; eyeG = 0x80; eyeB = 0x20;
            }

            std::vector<StickVtx> verts;
            verts.reserve(2400);

            // Standard pl00 humanoid skeleton indices:
            //   0=pelvis, 1=lowerSpine, 2=chest, 3=neck, 4=head, 5=headTop
            //   6=Rclavicle, 7=Rshoulder, 8=Relbow, 9=Rwrist, 10=Rhand
            //   12=Lclavicle, 13=Lshoulder, 14=Lelbow, 15=Lwrist, 16=Lhand
            //   17=hip, 18=Rthigh, 19=Rknee, 20=Rankle, 21=Rfoot
            //   22=Lthigh, 23=Lknee, 24=Lankle, 25=Lfoot
            auto limb = [&](uint8_t bA, uint8_t bB, float rA, float rB, uint8_t cr, uint8_t cg, uint8_t cb) {
                if (bA < bp.size() && bB < bp.size())
                    AppendCylinderStrip(verts, bp[bA], bp[bB], rA, rB, bA, bB, cr, cg, cb, 10);
            };
            auto joint = [&](uint8_t bIdx, float rad, uint8_t cr, uint8_t cg, uint8_t cb) {
                if (bIdx < bp.size())
                    AppendSphereStrip(verts, bp[bIdx], rad, rad, rad, bIdx, cr, cg, cb, 6, 10);
            };

            // Torso & neck (sleek martial-arts silhouette)
            limb(17, 1, 0.088f, 0.080f, bodyR, bodyG, bodyB);
            limb(1, 2, 0.082f, 0.105f, bodyR, bodyG, bodyB);
            limb(2, 3, 0.095f, 0.048f, bodyR, bodyG, bodyB);
            limb(3, 4, 0.046f, 0.042f, bodyR, bodyG, bodyB);

            // Shoulders & Arms
            limb(2, 7, 0.068f, 0.056f, bodyR, bodyG, bodyB);
            limb(7, 8, 0.054f, 0.046f, bodyR, bodyG, bodyB);
            limb(8, 9, 0.045f, 0.038f, bodyR, bodyG, bodyB);
            limb(9, 10, 0.042f, 0.048f, bandR, bandG, bandB); // Right fist wrap (God Hand!)

            limb(2, 13, 0.068f, 0.056f, bodyR, bodyG, bodyB);
            limb(13, 14, 0.054f, 0.046f, bodyR, bodyG, bodyB);
            limb(14, 15, 0.045f, 0.038f, bodyR, bodyG, bodyB);
            limb(15, 16, 0.042f, 0.048f, bandR, bandG, bandB); // Left fist wrap

            // Legs & Feet (anchored cleanly on y = 0.000m!)
            limb(17, 18, 0.072f, 0.066f, bodyR, bodyG, bodyB);
            limb(18, 19, 0.065f, 0.052f, bodyR, bodyG, bodyB);
            limb(19, 20, 0.050f, 0.040f, bodyR, bodyG, bodyB);
            limb(20, 21, 0.044f, 0.040f, jointR, jointG, jointB);

            limb(17, 22, 0.072f, 0.066f, bodyR, bodyG, bodyB);
            limb(22, 23, 0.065f, 0.052f, bodyR, bodyG, bodyB);
            limb(23, 24, 0.050f, 0.040f, bodyR, bodyG, bodyB);
            limb(24, 25, 0.044f, 0.040f, jointR, jointG, jointB);

            // Smooth joint spheres & fists
            joint(17, 0.088f, bodyR, bodyG, bodyB);
            joint(2, 0.098f, bodyR, bodyG, bodyB);
            joint(7, 0.058f, jointR, jointG, jointB);
            joint(8, 0.048f, jointR, jointG, jointB);
            joint(10, 0.055f, bandR, bandG, bandB);
            joint(13, 0.058f, jointR, jointG, jointB);
            joint(14, 0.048f, jointR, jointG, jointB);
            joint(16, 0.055f, bandR, bandG, bandB);
            joint(19, 0.054f, jointR, jointG, jointB);
            joint(23, 0.054f, jointR, jointG, jointB);

            // Grounded feet capsules (exact bottom at y = 0.000m)
            const Vec3 rfHeel = {bp[20].x, 0.036f, bp[20].z - 0.03f};
            const Vec3 rfToe = {bp[21].x, 0.036f, bp[21].z + 0.06f};
            AppendCylinderStrip(verts, rfHeel, rfToe, 0.036f, 0.034f, 20, 21, jointR, jointG, jointB, 8);
            const Vec3 lfHeel = {bp[24].x, 0.036f, bp[24].z - 0.03f};
            const Vec3 lfToe = {bp[25].x, 0.036f, bp[25].z + 0.06f};
            AppendCylinderStrip(verts, lfHeel, lfToe, 0.036f, 0.034f, 24, 25, jointR, jointG, jointB, 8);

            // Round Stickman Head + Headband + Expressive Eyes
            const Vec3 headCenter = {bp[4].x, bp[4].y + 0.115f, bp[4].z};
            AppendSphereStrip(verts, headCenter, 0.125f, 0.132f, 0.125f, 4, bodyR, bodyG, bodyB, 8, 14);
            // Headband ring around forehead
            AppendCylinderStrip(verts,
                                {headCenter.x, headCenter.y + 0.030f, headCenter.z},
                                {headCenter.x, headCenter.y + 0.065f, headCenter.z},
                                0.130f, 0.127f, 4, 4, bandR, bandG, bandB, 14);
            // Headband trailing tails at back of head (-Z)
            AppendCylinderStrip(verts,
                                {headCenter.x - 0.02f, headCenter.y + 0.045f, headCenter.z - 0.125f},
                                {headCenter.x - 0.07f, headCenter.y - 0.09f, headCenter.z - 0.28f},
                                0.022f, 0.008f, 4, 4, bandR, bandG, bandB, 6);
            AppendCylinderStrip(verts,
                                {headCenter.x + 0.02f, headCenter.y + 0.045f, headCenter.z - 0.125f},
                                {headCenter.x + 0.06f, headCenter.y - 0.12f, headCenter.z - 0.24f},
                                0.020f, 0.008f, 4, 4, bandR, bandG, bandB, 6);
            // Two expressive eyes (+Z face)
            AppendSphereStrip(verts, {headCenter.x - 0.042f, headCenter.y + 0.006f, headCenter.z + 0.114f},
                              0.022f, 0.015f, 0.015f, 4, eyeR, eyeG, eyeB, 4, 8);
            AppendSphereStrip(verts, {headCenter.x + 0.042f, headCenter.y + 0.006f, headCenter.z + 0.114f},
                              0.022f, 0.015f, 0.015f, 4, eyeR, eyeG, eyeB, 4, 8);

            // Clamp vertex Y >= 0.0f and measure bounds
            outMinY = 1e9f;
            outMaxY = -1e9f;
            for (auto &v : verts)
            {
                if (v.y < 0.0f)
                    v.y = 0.0f;
                outMinY = std::min(outMinY, v.y);
                outMaxY = std::max(outMaxY, v.y);
            }

            // Build single MDB with 32 bones and 1 submesh (texIndex = 0 -> our solid white TM3!)
            const uint16_t vCnt = static_cast<uint16_t>(verts.size());
            const uint32_t boneRel = 0x30u;
            const uint32_t vbRel = 0x230u; // 0x30 + 32*16 = 0x230
            const uint32_t posOff = 0x20u;
            const uint32_t normOff = static_cast<uint32_t>(AlignUp(posOff + static_cast<size_t>(vCnt) * 16u, 16u));
            const uint32_t uvOff = static_cast<uint32_t>(AlignUp(normOff + static_cast<size_t>(vCnt) * 4u, 16u));
            const uint32_t colOff = static_cast<uint32_t>(AlignUp(uvOff + static_cast<size_t>(vCnt) * 4u, 16u));
            const uint32_t weiOff = static_cast<uint32_t>(AlignUp(colOff + static_cast<size_t>(vCnt) * 4u, 16u));
            const uint32_t vbSize = static_cast<uint32_t>(AlignUp(weiOff + static_cast<size_t>(vCnt) * 8u, 16u));
            const size_t mdbSize = AlignUp(vbRel + vbSize, 16u);

            std::vector<uint8_t> mdb(mdbSize, 0u);
            std::memcpy(mdb.data(), "mdb\0", 4);
            WriteU32LE(mdb.data() + 4, boneRel);
            WriteU16LE(mdb.data() + 8, 32u);
            WriteU16LE(mdb.data() + 10, 1u);
            WriteF32LE(mdb.data() + 0x1c, 1.0f); // mdbFlag != 0 (0x3f800000 -> upper u16 = 0x3f80, non-room character MDB!)
            WriteU32LE(mdb.data() + 0x20, vbRel);

            for (size_t b = 0; b < 32u; ++b)
            {
                uint8_t *dstB = mdb.data() + boneRel + b * 16u;
                if (b < pl00Bones.size())
                {
                    WriteF32LE(dstB + 0, pl00Bones[b].x);
                    WriteF32LE(dstB + 4, pl00Bones[b].y);
                    WriteF32LE(dstB + 8, pl00Bones[b].z);
                    WriteI16LE(dstB + 12, pl00Bones[b].child);
                    WriteI16LE(dstB + 14, pl00Bones[b].parent);
                }
                else
                {
                    WriteI16LE(dstB + 12, -1);
                    WriteI16LE(dstB + 14, 4);
                }
            }

            uint8_t *vh = mdb.data() + vbRel;
            WriteU32LE(vh + 0, posOff);
            WriteU32LE(vh + 4, normOff);
            WriteU32LE(vh + 8, uvOff);
            WriteU32LE(vh + 12, colOff);
            WriteU32LE(vh + 16, weiOff);
            WriteU16LE(vh + 20, vCnt);
            WriteU16LE(vh + 22, 0u); // material/texture 0

            auto encodeNorm = [](float n) -> uint8_t {
                const float clamped = std::clamp(n, -1.0f, 1.0f);
                // Real pl00.dat MDB normals are signed int8_t (-127..+127)
                return static_cast<uint8_t>(static_cast<int8_t>(
                    std::clamp(static_cast<int>(std::lround(clamped * 127.0f)), -127, 127)));
            };

            for (uint16_t k = 0; k < vCnt; ++k)
            {
                const StickVtx &sv = verts[k];
                uint8_t *vp = vh + posOff + k * 16u;
                WriteF32LE(vp + 0, sv.x);
                WriteF32LE(vp + 4, sv.y);
                WriteF32LE(vp + 8, sv.z);
                WriteU32LE(vp + 12, sv.adc);

                uint8_t *np = vh + normOff + k * 4u;
                np[0] = encodeNorm(sv.nx);
                np[1] = encodeNorm(sv.ny);
                np[2] = encodeNorm(sv.nz);
                np[3] = 0u;

                uint8_t *up = vh + uvOff + k * 4u;
                WriteI16LE(up + 0, 2048);  // u = 0.5
                WriteI16LE(up + 2, -2048); // v = 0.5

                uint8_t *cp = vh + colOff + k * 4u;
                cp[0] = sv.r;
                cp[1] = sv.g;
                cp[2] = sv.b;
                cp[3] = sv.a;

                uint8_t *wp = vh + weiOff + k * 8u;
                wp[0] = 0u;
                wp[1] = static_cast<uint8_t>(sv.bone0 * 4u);
                wp[2] = static_cast<uint8_t>(sv.bone1 * 4u);
                wp[3] = 0u;
                wp[4] = sv.w0;
                wp[5] = sv.w1;
                wp[6] = 0u;
                wp[7] = 0u;
            }

            // Wrap single MDB into SCR container ("body")
            const size_t mdbOff = 0x20u;
            const size_t nodeOff = AlignUp(mdbOff + mdb.size(), 16u);
            const size_t totalSize = AlignUp(nodeOff + 0x70u, 64u);
            outScr.assign(totalSize, 0u);
            std::memcpy(outScr.data(), "scr\0", 4);
            WriteU32LE(outScr.data() + 4, 3u);
            WriteU16LE(outScr.data() + 8, 1u);
            WriteU32LE(outScr.data() + 0x10, static_cast<uint32_t>(nodeOff));
            std::memcpy(outScr.data() + mdbOff, mdb.data(), mdb.size());

            uint8_t *nh = outScr.data() + nodeOff;
            WriteI32LE(nh + 0, static_cast<int32_t>(mdbOff) - static_cast<int32_t>(nodeOff));
            WriteU32LE(nh + 4, 0u);
            std::memcpy(nh + 8, "body\0\0\0\0", 8);
            WriteF32LE(nh + 0x10, 1.0f);
            WriteF32LE(nh + 0x14, 1.0f);
            WriteF32LE(nh + 0x18, 1.0f);
            WriteU32LE(nh + 0x34, 0u);
            WriteU32LE(nh + 0x38, 1u);
            WriteF32LE(nh + 0x40, 600.0f); // Standard draw distance (0x44160000)
            nh[0x46] = 0x7fu;
            return true;
        }

        // ------------------------------------------------------------------
        // Native Moveset Builder (Authentic Enemy MOT + Player-Compatible SEQ
        // + Curated Fitting In-Game God Hand Gap-Fill Moves)
        // ------------------------------------------------------------------
        struct HitWindow
        {
            uint16_t start = 0;
            uint16_t end = 0;
            uint32_t mask = 1u; // 0x1=right limb, 0x2=left limb
        };

        std::vector<uint8_t> SynthesizePlayerSeq(uint16_t totalFrames,
                                                 const std::vector<HitWindow> &hits,
                                                 float speedMult)
        {
            // Layout (fits comfortably in 192 bytes, 64-byte aligned):
            //   +0x00 (32B): SEQ\0 header
            //   +0x20 (8B * spdCnt): speed entries (u16 start, u16 end, f32 speed)
            //   seOff (12B * seCnt): sound effect entries (u16 frame, u16 seId, u16 rng, u16 pad, u8 bank=0, ...)
            //   flagOff (8B * flagCnt): flag windows (u16 start, u16 end, u32 bits)
            std::vector<std::pair<uint16_t, uint16_t>> seList; // (frame, seId in bank 0)
            std::vector<HitWindow> flagList;

            const uint16_t safeFrames = std::max<uint16_t>(totalFrames, 14u);
            uint16_t lastHitEnd = safeFrames / 2u;

            for (size_t i = 0; i < hits.size() && i < 5u; ++i)
            {
                HitWindow h = hits[i];
                if (h.start >= safeFrames)
                    h.start = safeFrames > 4u ? safeFrames - 4u : 0u;
                // Ensure crisp >= 3-frame hit window so blows reliably connect at 30/60 FPS
                if (h.end < h.start + 2u)
                    h.end = std::min<uint16_t>(safeFrames - 1u, h.start + 3u);
                if (h.end >= safeFrames)
                    h.end = safeFrames - 1u;
                flagList.push_back(h);
                if (h.end > lastHitEnd)
                    lastHitEnd = h.end;

                // Player bank-0 crisp swing whoosh SE right before hit frame
                const uint16_t seFrame = (h.start >= 2u) ? static_cast<uint16_t>(h.start - 2u) : 0u;
                const uint16_t seId = (h.mask & 0x2u) ? 0x001cu : 0x0018u;
                seList.push_back({seFrame, seId});
            }
            if (flagList.empty())
            {
                const uint16_t mid = safeFrames / 3u;
                flagList.push_back({mid, static_cast<uint16_t>(std::min<int>(safeFrames - 1, mid + 3)), 0x1u});
                lastHitEnd = mid + 3u;
                seList.push_back({mid > 2u ? static_cast<uint16_t>(mid - 2u) : 0u, 0x0018u});
            }

            // Player combat feel flags (verified from pl00 SEQs):
            //   0x0010 = combo cancel window (always >= 8 frames before end so 6-hit chains flow smoothly!)
            //   0x0020 = walk/move cancel window (recovery -> end)
            //   0x0040 = dodge cancel window (0 -> end, authentic God Hand feel!)
            //   0x8000 = lock-on/target tracking during wind-up (0 -> lastHitEnd)
            const uint16_t maxComboStart = (safeFrames > 8u) ? static_cast<uint16_t>(safeFrames - 8u) : 0u;
            const uint16_t comboStart = std::min<uint16_t>(maxComboStart, static_cast<uint16_t>(lastHitEnd + 2u));
            const uint16_t walkStart = std::min<uint16_t>(safeFrames - 1u, static_cast<uint16_t>(comboStart + 5u));
            flagList.push_back({comboStart, safeFrames, 0x00000010u});
            flagList.push_back({walkStart, safeFrames, 0x00000020u});
            flagList.push_back({0u, safeFrames, 0x00000040u});
            flagList.push_back({0u, std::min<uint16_t>(safeFrames, static_cast<uint16_t>(lastHitEnd + 1u)), 0x00008000u});

            const uint16_t spdOff = 0x20u;
            const uint16_t spdCnt = (std::fabs(speedMult - 1.0f) > 0.02f) ? 1u : 0u;
            const uint16_t seOff = static_cast<uint16_t>(spdOff + spdCnt * 8u);
            const uint16_t seCnt = static_cast<uint16_t>(seList.size());
            const uint16_t flagOff = static_cast<uint16_t>(seOff + seCnt * 12u);
            const uint16_t flagCnt = static_cast<uint16_t>(flagList.size());
            const uint16_t effOff = static_cast<uint16_t>(flagOff + flagCnt * 8u);
            const size_t totalSz = AlignUp(effOff + 16u, 64u);

            std::vector<uint8_t> seq(totalSz, 0u);
            std::memcpy(seq.data(), "SEQ\0", 4);
            WriteU16LE(seq.data() + 0x08, spdOff);
            WriteU16LE(seq.data() + 0x0a, spdCnt);
            WriteU16LE(seq.data() + 0x0c, seOff);
            WriteU16LE(seq.data() + 0x0e, seCnt);
            WriteU16LE(seq.data() + 0x10, flagOff);
            WriteU16LE(seq.data() + 0x12, flagCnt);
            WriteU16LE(seq.data() + 0x14, effOff);
            WriteU16LE(seq.data() + 0x16, 0u); // effCnt = 0 (never invoke enemy VFX bank on player!)
            // Version bytes matching pl00 SEQs (+0x18..+0x1f = 01 01 01 01 01 ef ef ef)
            seq[0x18] = 1u; seq[0x19] = 1u; seq[0x1a] = 1u; seq[0x1b] = 1u;
            seq[0x1c] = 1u; seq[0x1d] = 0xefu; seq[0x1e] = 0xefu; seq[0x1f] = 0xefu;

            if (spdCnt == 1u)
            {
                WriteU16LE(seq.data() + spdOff + 0, 0u);
                WriteU16LE(seq.data() + spdOff + 2, safeFrames);
                WriteF32LE(seq.data() + spdOff + 4, speedMult);
            }
            for (size_t i = 0; i < seList.size(); ++i)
            {
                uint8_t *p = seq.data() + seOff + i * 12u;
                WriteU16LE(p + 0, seList[i].first);
                WriteU16LE(p + 2, seList[i].second);
                WriteU16LE(p + 4, 0u);
                WriteU16LE(p + 6, 0u);
                p[8] = 0u; // bank 0 = player SE bank (safe everywhere!)
            }
            for (size_t i = 0; i < flagList.size(); ++i)
            {
                uint8_t *p = seq.data() + flagOff + i * 8u;
                WriteU16LE(p + 0, flagList[i].start);
                WriteU16LE(p + 2, flagList[i].end);
                WriteU32LE(p + 4, flagList[i].mask);
            }
            return seq;
        }

        bool ExtractEnemyMove(const std::vector<uint8_t> &dat,
                              uint32_t motSlot, uint32_t seqSlot,
                              uint8_t comboId, uint8_t comboStep,
                              uint16_t baseSkillId, float speedMult,
                              const char *label,
                              NativeMoveEntry &out,
                              const std::vector<HitWindow> *overrideHits = nullptr)
        {
            out = NativeMoveEntry{};
            out.comboId = comboId;
            out.comboStep = comboStep;
            out.baseSkillId = baseSkillId;
            out.label = label;

            DatSlice mSlice{}, sSlice{};
            if (!GetDatSlice(dat, motSlot, mSlice) || mSlice.size < 32u)
                return false;
            const uint8_t *mp = dat.data() + mSlice.offset;
            if (std::memcmp(mp, "mtb3", 4) != 0)
                return false;
            const uint16_t frames = ReadU16LE(mp + 4);
            if (frames < 5u || frames > 240u)
                return false;

            std::vector<HitWindow> hits;
            if (overrideHits && !overrideHits->empty())
            {
                hits = *overrideHits;
            }
            else if (GetDatSlice(dat, seqSlot, sSlice) && sSlice.size >= 0x20u &&
                     std::memcmp(dat.data() + sSlice.offset, "SEQ\0", 4) == 0)
            {
                const uint8_t *sp = dat.data() + sSlice.offset;
                const uint16_t fOff = ReadU16LE(sp + 0x10);
                const uint16_t fCnt = ReadU16LE(sp + 0x12);
                for (uint16_t k = 0; k < fCnt; ++k)
                {
                    if (static_cast<size_t>(fOff) + (k + 1u) * 8u > sSlice.size)
                        break;
                    const uint16_t st = ReadU16LE(sp + fOff + k * 8u + 0);
                    const uint16_t en = ReadU16LE(sp + fOff + k * 8u + 2);
                    const uint32_t bits = ReadU32LE(sp + fOff + k * 8u + 4);
                    if (bits & 0x3u)
                        hits.push_back({st, en, bits & 0x3u});
                }
            }

            out.usesNativeMot = true;
            out.motData.assign(mp, mp + mSlice.size);
            // Force one-shot playback (flags byte +7 = 0) so looping idle/run MOTs (e.g. ema2[15])
            // always terminate cleanly when used as an attack!
            out.motData[7] = 0u;
            out.seqData = SynthesizePlayerSeq(frames, hits, speedMult);
            return true;
        }

        bool ExtractCircleGagMot(const std::vector<uint8_t> &dat,
                                 uint32_t motSlot, uint8_t kind,
                                 const char *label,
                                 std::vector<CircleGagEntry> &outGags)
        {
            DatSlice mSlice{};
            if (!GetDatSlice(dat, motSlot, mSlice) || mSlice.size < 32u || mSlice.size > 12288u)
                return false;
            const uint8_t *mp = dat.data() + mSlice.offset;
            if (std::memcmp(mp, "mtb3", 4) != 0)
                return false;
            CircleGagEntry g{};
            g.kind = kind;
            g.label = label;
            g.motData.assign(mp, mp + mSlice.size);
            outGags.push_back(std::move(g));
            return true;
        }

        NativeMoveEntry MakeGapFillMove(uint8_t comboId, uint8_t comboStep,
                                        uint16_t skillId, const char *label)
        {
            NativeMoveEntry e{};
            e.comboId = comboId;
            e.comboStep = comboStep;
            e.baseSkillId = skillId;
            e.usesNativeMot = false;
            e.label = label;
            return e;
        }

        // ------------------------------------------------------------------
        // Town Citizen (em/ema2.dat) — 100% Real Capcom-Rigged Comedy Moveset!
        //   Uses authentic Clover Studio mtb3 animations from em/ema2.dat (Town
        //   Citizen's own panic/flee/flail/trip/cower/wave MOTs!), em/em42.dat
        //   (sassy slaps & 5-hit panic barrage), em/em06.dat (belly-shoves/leaps),
        //   em/em00.dat (real Capcom Spank & Circle grabs!), and pl/pl00.dat
        //   (Drunken Twist, Bitch Slap, Spinning Flurry) — ZERO procedural bone
        //   glitches, 100% authentic Capcom Foot IK & 0x7f sentinel!
        // ------------------------------------------------------------------
        void PopulateTownCitizenMoveset(const IsoArchiveIndex &idx,
                                        const std::vector<uint8_t> &pl00Dat,
                                        const std::vector<uint8_t> *ema2Dat,
                                        std::vector<NativeMoveEntry> &out,
                                        std::vector<CircleGagEntry> &outGags)
        {
            out.clear();
            outGags.clear();

            std::vector<uint8_t> em42Dat, em06Dat, em00Dat;
            const bool hasEm42 = ReadAfsBlob(idx, "em/em42.dat", em42Dat);
            const bool hasEm06 = ReadAfsBlob(idx, "em/em06.dat", em06Dat);
            const bool hasEm00 = ReadAfsBlob(idx, "em/em00.dat", em00Dat);

            auto addMove = [&](const std::vector<uint8_t> *srcDat,
                               uint32_t motSlot, uint32_t seqSlot,
                               uint8_t cid, uint8_t step,
                               uint16_t baseSkill, float spd,
                               const char *lbl,
                               std::vector<HitWindow> customHits = {}) {
                NativeMoveEntry e{};
                const std::vector<HitWindow> *hp = customHits.empty() ? nullptr : &customHits;
                if (srcDat && ExtractEnemyMove(*srcDat, motSlot, seqSlot, cid, step, baseSkill, spd, lbl, e, hp))
                {
                    out.push_back(std::move(e));
                }
                else
                {
                    out.push_back(MakeGapFillMove(cid, step, baseSkill, lbl));
                }
            };

            // Square 6-hit absurd gag combo:
            //   1) Sassy Panic Slap (em42[1433])
            //   2) Double Flailing Slap (em42[1437])
            //   3) Citizen's OWN Frantic Arm-Wave Panic Flurry! (ema2[85], 3-hit!)
            //   4) Drunken Staggering Hip-Bump (pl00[459] Drunken Twist!)
            //   5) Citizen's OWN Accidental Trip-Faceplant Headbutt! (ema2[27], HIGH STUN -> pops O!)
            //   6) Citizen's OWN Polite "Excuse Me!" Wave of Doom! (ema2[77], 100-POWER MEGA BLOWAWAY!)
            addMove(hasEm42 ? &em42Dat : &pl00Dat, hasEm42 ? 1433u : 491u, hasEm42 ? 1434u : 492u,
                    0, 0, 2,  1.30f, "Panic Backhand Slap (em42)");
            addMove(hasEm42 ? &em42Dat : &pl00Dat, hasEm42 ? 1437u : 491u, hasEm42 ? 1438u : 492u,
                    0, 1, 19, 1.45f, "Double Flailing Slap (em42)");
            addMove(ema2Dat, 85u, 86u, 0, 2, 44, 1.55f, "Get Away! Panic Arm-Flail (ema2)",
                    {{8, 12, 0x1u}, {16, 20, 0x2u}, {24, 28, 0x3u}});
            addMove(&pl00Dat, 459u, 460u, 0, 3, 54, 1.45f, "Drunken Stagger Hip-Bump (pl00)",
                    {{20, 26, 0x3u}, {40, 46, 0x1u}});
            addMove(ema2Dat, 27u, 28u, 0, 4, 56, 1.20f, "Accidental Trip Headbutt [Stun!] (ema2)",
                    {{7, 13, 0x3u}});
            addMove(ema2Dat, 77u, 78u, 0, 5, 68, 1.45f, "Polite Excuse-Me Wave [100 PWR!] (ema2)",
                    {{18, 25, 0x1u}});

            // Neutral Triangle (slot 1): 5-Hit Hysterical Slap Barrage [60 PWR Guard Crush!]
            addMove(hasEm42 ? &em42Dat : &pl00Dat, hasEm42 ? 1400u : 380u, hasEm42 ? 1401u : 381u,
                    1, 0, 60, 1.65f, "5-Hit Hysterical Slap Barrage [60 PWR] (em42)");
            // Neutral Cross (slot 2): Citizen's OWN Cower-Fakeout Rocket Launch!
            addMove(ema2Dat, 17u, 18u, 2, 0, 39, 1.45f, "Please Don't Hurt Me! Fake-Out Launch (ema2)",
                    {{14, 21, 0x3u}});

            // Down + Square / Triangle / Cross (slots 3, 4, 5)
            addMove(ema2Dat, 83u, 84u, 3, 0, 49, 1.55f, "Frantic Jumping Panic-Wave Upper (ema2)",
                    {{14, 22, 0x3u}});
            addMove(hasEm06 ? &em06Dat : &pl00Dat, hasEm06 ? 565u : 67u, hasEm06 ? 566u : 68u,
                    4, 0, 31, 1.55f, "Wind-Up Belly-Shove Guard Break (em06)");
            addMove(hasEm42 ? &em42Dat : &pl00Dat, hasEm42 ? 1403u : 348u, hasEm42 ? 1404u : 349u,
                    5, 0, 52, 1.40f, "Desperate Panic Floor-Slide Sweep (em42)");

            // Forward (Up) + Triangle / Cross (slots 6, 7)
            addMove(&pl00Dat, 491u, 492u, 6, 0, 61, 1.40f, "Hyper Sassy Granny-Smack (pl00)",
                    {{14, 20, 0x1u}, {26, 32, 0x2u}});
            addMove(&pl00Dat, 44u, 45u, 7, 0, 56, 1.45f, "Spinning Panic Slap-Flurry [Stun!] (pl00)",
                    {{10, 15, 0x1u}, {20, 25, 0x2u}, {30, 36, 0x3u}});

            // Dash + Square / Triangle / Cross (slots 8, 9, 10)
            addMove(ema2Dat, 15u, 16u, 8, 0, 45, 1.35f, "Panic-Flee Flailing Stampede (Dash+Sq)",
                    {{5, 10, 0x3u}, {14, 19, 0x3u}, {23, 28, 0x3u}});
            addMove(ema2Dat, 93u, 94u, 9, 0, 60, 1.60f, "Accidental Sprawling Dive [60 PWR] (Dash+Tri)",
                    {{16, 30, 0x3u}});
            addMove(hasEm06 ? &em06Dat : &pl00Dat, hasEm06 ? 577u : 71u, hasEm06 ? 578u : 72u,
                    10, 0, 39, 1.50f, "Leaping Panic Belly-Launch (Dash+X)");

            // Hilarious Out-of-Context Circle (O) Contextual Gags — 100% Real Capcom mtb3!
            //   Stunned Enemy O (kind=0, rotates on every stunned grab!):
            if (hasEm00)
                ExtractCircleGagMot(em00Dat, 511u, 0u, "Out-of-Context Citizen Spanking! (em00)", outGags);
            if (ema2Dat)
                ExtractCircleGagMot(*ema2Dat, 85u, 0u, "Hysterical Panic Arm-Flail! (ema2)", outGags);
            if (hasEm00)
                ExtractCircleGagMot(em00Dat, 1325u, 0u, "Dominatrix Spank Finisher! (em00)", outGags);
            if (ema2Dat)
                ExtractCircleGagMot(*ema2Dat, 59u, 0u, "Dramatic Scolding & Pleading Flail! (ema2)", outGags);

            //   Downed Enemy O Stomp Loop (kind=1): Citizen's REAL Terrified Running-in-Place Arm Flail!
            if (ema2Dat)
                ExtractCircleGagMot(*ema2Dat, 15u, 1u, "Manic Panic-Run Temper Tantrum! (ema2)", outGags);
            //   Downed Enemy O Stomp Finisher (kind=2): Citizen's REAL Accidental Faceplant Body-Slam!
            if (ema2Dat)
                ExtractCircleGagMot(*ema2Dat, 27u, 2u, "Accidental Faceplant Body-Slam! (ema2)", outGags);
        }

        // Stickman Directional & Dash Martial Arts Moves — 100% Real Capcom pl00.dat mtb3!
        void PopulateStickmanDirectionalMoves(const std::vector<uint8_t> &pl00Dat,
                                              std::vector<NativeMoveEntry> &out)
        {
            auto addPlMove = [&](uint32_t motSlot, uint32_t seqSlot,
                                 uint8_t cid, uint16_t baseSkill, float spd,
                                 const char *lbl, std::vector<HitWindow> hits) {
                NativeMoveEntry e{};
                if (ExtractEnemyMove(pl00Dat, motSlot, seqSlot, cid, 0, baseSkill, spd, lbl, e, &hits))
                    out.push_back(std::move(e));
                else
                    out.push_back(MakeGapFillMove(cid, 0, baseSkill, lbl));
            };

            addPlMove(71u,  72u,  6, 38, 1.20f, "Stickman Flying Dragon Kick (Up+Tri)",   {{18, 28, 0x1u}});
            addPlMove(328u, 329u, 7, 49, 1.20f, "Stickman High Launcher Kick (Up+X)",     {{14, 22, 0x1u}});
            addPlMove(394u, 395u, 8, 61, 1.25f, "Stickman Flying Blowaway Kick (Dash+Sq)", {{14, 24, 0x1u}});
            addPlMove(181u, 182u, 9, 60, 1.35f, "Stickman 360 Hurricane Spin (Dash+Tri)", {{18, 28, 0x3u}, {40, 52, 0x3u}});
            addPlMove(40u,  41u, 10, 39, 1.25f, "Stickman Rising Dragon Uppercut (Dash+X)", {{14, 24, 0x1u}});
        }

        // ------------------------------------------------------------------
        // GodlyHandMan (Godly Hand Man) — Exact Gene-Cadence 3-Tier SEQ Builder &
        // 52-MOT Native PS2 Asset Loader (ZERO alterations to models 0..8!)
        // ------------------------------------------------------------------
        struct SpeedSeg
        {
            uint16_t start = 0;
            uint16_t end = 0;
            float speed = 1.0f;
        };

        std::vector<uint8_t> SynthesizeGodlyHandManSeq(
            uint16_t totalFrames,
            const std::vector<HitWindow> &hits,
            const std::vector<SpeedSeg> &speeds,
            const std::vector<std::pair<uint16_t, uint16_t>> &seList,
            uint16_t cancel10Start,
            uint16_t walk20Start,
            uint16_t aimEnd,
            const std::vector<HitWindow> &extraFlags = {})
        {
            const uint16_t safeFrames = std::max<uint16_t>(totalFrames, 14u);
            std::vector<HitWindow> flagList;
            flagList.reserve(hits.size() + extraFlags.size() + 5u);

            for (const auto &h : hits)
            {
                const uint16_t st = std::min<uint16_t>(h.start, safeFrames - 2u);
                const uint16_t en = std::min<uint16_t>(std::max<uint16_t>(h.end, static_cast<uint16_t>(st + 2u)), safeFrames - 1u);
                flagList.push_back({st, en, h.mask});
            }
            for (const auto &ef : extraFlags)
                flagList.push_back(ef);

            // Authentic Gene player combat feel flags (verified from SLUS_215.03 + pl00.dat):
            //   0x0010 = Square combo-cancel window (opens immediately on/1f after hit!)
            //   0x0020 = walk/movement cancel window
            //   0x0040 = right-stick dodge cancel window (0..end)
            //   0x4000 | 0x8000 = target lock-on & facing tracking during startup
            flagList.push_back({std::min<uint16_t>(cancel10Start, safeFrames - 1u), safeFrames, 0x00000010u});
            flagList.push_back({std::min<uint16_t>(walk20Start, safeFrames - 1u), safeFrames, 0x00000020u});
            flagList.push_back({0u, safeFrames, 0x00000040u});
            if (aimEnd > 0u)
                flagList.push_back({0u, std::min<uint16_t>(aimEnd, safeFrames), 0x0000c000u});

            const uint16_t spdOff = 0x20u;
            const uint16_t spdCnt = static_cast<uint16_t>(speeds.size());
            const uint16_t seOff = static_cast<uint16_t>(spdOff + spdCnt * 8u);
            const uint16_t seCnt = static_cast<uint16_t>(seList.size());
            const uint16_t flagOff = static_cast<uint16_t>(seOff + seCnt * 12u);
            const uint16_t flagCnt = static_cast<uint16_t>(flagList.size());
            const uint16_t effOff = static_cast<uint16_t>(flagOff + flagCnt * 8u);
            const size_t totalSz = AlignUp(effOff + 16u, 64u);

            std::vector<uint8_t> seq(totalSz, 0u);
            std::memcpy(seq.data(), "SEQ\0", 4);
            WriteU16LE(seq.data() + 0x08, spdOff);
            WriteU16LE(seq.data() + 0x0a, spdCnt);
            WriteU16LE(seq.data() + 0x0c, seOff);
            WriteU16LE(seq.data() + 0x0e, seCnt);
            WriteU16LE(seq.data() + 0x10, flagOff);
            WriteU16LE(seq.data() + 0x12, flagCnt);
            WriteU16LE(seq.data() + 0x14, effOff);
            WriteU16LE(seq.data() + 0x16, 0u);
            seq[0x18] = 1u; seq[0x19] = 1u; seq[0x1a] = 1u; seq[0x1b] = 1u;
            seq[0x1c] = 1u; seq[0x1d] = 0xefu; seq[0x1e] = 0xefu; seq[0x1f] = 0xefu;

            for (size_t i = 0; i < speeds.size(); ++i)
            {
                uint8_t *p = seq.data() + spdOff + i * 8u;
                WriteU16LE(p + 0, speeds[i].start);
                WriteU16LE(p + 2, speeds[i].end);
                WriteF32LE(p + 4, speeds[i].speed);
            }
            for (size_t i = 0; i < seList.size(); ++i)
            {
                uint8_t *p = seq.data() + seOff + i * 12u;
                WriteU16LE(p + 0, seList[i].first);
                WriteU16LE(p + 2, seList[i].second);
                WriteU16LE(p + 4, 0u);
                WriteU16LE(p + 6, 0u);
                p[8] = 0u; // Player bank 0 SFX
            }
            for (size_t i = 0; i < flagList.size(); ++i)
            {
                uint8_t *p = seq.data() + flagOff + i * 8u;
                WriteU16LE(p + 0, flagList[i].start);
                WriteU16LE(p + 2, flagList[i].end);
                WriteU32LE(p + 4, flagList[i].mask);
            }
            return seq;
        }

        bool PopulateGodlyHandManAssets(NativeCharacterAssets &out)
        {
            size_t tm3Sz = 0, scrSz = 0, motCount = 0;
            const uint8_t *tm3Ptr = GetGodlyHandManTm3Data(tm3Sz);
            const uint8_t *scrPtr = GetGodlyHandManScrData(scrSz);
            const EmbeddedGodlyHandManMot *motTbl = GetGodlyHandManMotTable(motCount);
            if (!tm3Ptr || tm3Sz < 64u || !scrPtr || scrSz < 64u || !motTbl || motCount == 0u)
                return false;

            out.tm3Data.assign(tm3Ptr, tm3Ptr + tm3Sz);
            out.mdData.assign(scrPtr, scrPtr + scrSz);
            // Normalize embedded godly_hand_man.scr node header (+0x34..+0x4b) to match Gene pl00.dat layout:
            //   +0x34=0 (flags), +0x38=0, +0x3c=1, +0x40=0 (layer byte +0x43 == 0), +0x44=600.0f, +0x4a=0x7f
            if (out.mdData.size() >= 0x20u && std::memcmp(out.mdData.data(), "scr\0", 4) == 0)
            {
                const uint16_t nCnt = ReadU16LE(out.mdData.data() + 8u);
                for (uint16_t ni = 0; ni < nCnt; ++ni)
                {
                    if (0x10u + ni * 4u + 4u > out.mdData.size())
                        break;
                    const uint32_t nOff = ReadU32LE(out.mdData.data() + 0x10u + ni * 4u);
                    if (nOff + 0x50u <= out.mdData.size())
                    {
                        uint8_t *np = out.mdData.data() + nOff;
                        WriteU32LE(np + 0x34u, 0u);
                        WriteU32LE(np + 0x38u, 0u);
                        WriteU32LE(np + 0x3cu, 1u);
                        WriteU32LE(np + 0x40u, 0u);
                        WriteF32LE(np + 0x44u, 600.0f);
                        WriteU32LE(np + 0x48u, 0x007f0000u);
                    }
                }
            }
            out.scrNodeCount = ReadU16LE(out.mdData.data() + 8);
            out.boneCount = 32;
            out.minVertexY = 0.0004f;
            out.maxVertexY = 1.8547f;

            auto addGodlyHandManMove = [&](const char *motName,
                                      uint8_t cid, uint8_t step, uint16_t baseSkill,
                                      const char *label,
                                      const std::vector<HitWindow> &hits,
                                      const std::vector<SpeedSeg> &normSpd,
                                      const std::vector<SpeedSeg> &unlSpd,
                                      const std::vector<std::pair<uint16_t, uint16_t>> &seList,
                                      uint16_t cancel10, uint16_t walk20, uint16_t aimEnd,
                                      const std::vector<HitWindow> &extraFlags = {}) {
                const EmbeddedGodlyHandManMot *em = FindGodlyHandManMotByName(motName);
                if (!em || !em->data || em->size < 32u)
                {
                    out.moveset.push_back(MakeGapFillMove(cid, step, baseSkill, label));
                    return;
                }
                NativeMoveEntry e{};
                e.comboId = cid;
                e.comboStep = step;
                e.baseSkillId = baseSkill;
                e.usesNativeMot = true;
                e.label = label;
                e.motData.assign(em->data, em->data + em->size);
                e.motData[7] = 0u; // One-shot playback
                e.seqData = SynthesizeGodlyHandManSeq(em->frames, hits, {}, seList, cancel10, walk20, aimEnd, extraFlags);
                e.seqDataNormal = SynthesizeGodlyHandManSeq(em->frames, hits, normSpd, seList, cancel10, walk20, aimEnd, extraFlags);
                e.seqDataUnleashed = SynthesizeGodlyHandManSeq(em->frames, hits, unlSpd, seList, cancel10, walk20, aimEnd, extraFlags);
                out.moveset.push_back(std::move(e));
            };

            // Square chain (4 default slots + slots 5..6 when upgraded) — Sakuga GHM combat overhaul!
            // Multi-segment anime speed curves: fast startup -> meaty impact weight right on hit contact -> snappy recovery!
            addGodlyHandManMove("sq1_normal_jab", 0, 0, 0, "Normal Punch: Snap-Step Left Jab",
                           {{6, 9, 0x2u}}, {{0, 5, 1.32f}, {5, 9, 0.85f}, {9, 22, 1.25f}},
                           {{0, 5, 1.75f}, {5, 9, 1.15f}, {9, 22, 1.65f}},
                           {{5, 0x0018u}}, 9, 15, 7);
            addGodlyHandManMove("sq2_normal_straight", 0, 1, 4, "Normal Punch: Corkscrew Right Straight",
                           {{8, 11, 0x1u}}, {{0, 7, 1.32f}, {7, 11, 0.82f}, {11, 24, 1.25f}},
                           {{0, 7, 1.75f}, {7, 11, 1.10f}, {11, 24, 1.65f}},
                           {{7, 0x0014u}}, 11, 17, 9);
            addGodlyHandManMove("sq3_normal_hook", 0, 2, 10, "Normal Punch: Haymaker Whip Hook",
                           {{9, 12, 0x2u}}, {{0, 8, 1.30f}, {8, 13, 0.80f}, {13, 28, 1.25f}},
                           {{0, 8, 1.72f}, {8, 13, 1.08f}, {13, 28, 1.65f}},
                           {{8, 0x0017u}}, 13, 21, 10);
            addGodlyHandManMove("sq4_normal_uppercut", 0, 3, 39, "Normal Punch: Sky-Splitter Uppercut [Launcher]",
                           {{11, 14, 0x1u}}, {{0, 6, 1.22f}, {6, 11, 1.42f}, {11, 15, 0.72f}, {15, 30, 1.20f}},
                           {{0, 6, 1.60f}, {6, 11, 1.85f}, {11, 15, 1.00f}, {15, 30, 1.55f}},
                           {{9, 0x0016u}}, 17, 23, 11);
            addGodlyHandManMove("sq5_short_consecutive", 0, 4, 3, "Consecutive Normal Punches Blitz (5-Hit)",
                           {{5, 7, 0x2u}, {10, 12, 0x1u}, {15, 17, 0x2u}, {20, 22, 0x1u}, {25, 29, 0x2u}},
                           {{3, 24, 1.48f}, {24, 30, 0.78f}, {30, 40, 1.25f}},
                           {{0, 25, 1.90f}, {25, 30, 1.15f}, {30, 40, 1.65f}},
                           {{4, 0x0018u}, {9, 0x0014u}, {14, 0x0018u}, {19, 0x0014u}, {24, 0x001cu}},
                           30, 34, 26);
            addGodlyHandManMove("sq6_slightly_serious", 0, 5, 60, "Death-Sign Serious Straight (Finisher)",
                           {{12, 15, 0x1u}}, {{0, 9, 1.15f}, {9, 12, 1.45f}, {12, 17, 0.68f}, {17, 36, 1.25f}},
                           {{0, 9, 1.55f}, {9, 12, 1.85f}, {12, 17, 0.95f}, {17, 36, 1.60f}},
                           {{10, 0x0016u}}, 20, 26, 12);

            // Non-Square Default Slots (Tri=Headbutt, X=Garou Boot-Blast, Dn+Sq=Earth-Shovel, Dn+Tri=Death Cannon, Dn+X=Low Sweep)
            addGodlyHandManMove("tri_serious_headbutt", 1, 0, 29, "Serious Headbutt Slam (Guard Break)",
                           {{10, 13, 0x1u}}, {{0, 6, 1.18f}, {6, 10, 1.45f}, {10, 14, 0.72f}, {14, 30, 1.20f}},
                           {{0, 6, 1.55f}, {6, 10, 1.85f}, {10, 14, 1.00f}, {14, 30, 1.55f}},
                           {{8, 0x001cu}}, 17, 22, 10);
            addGodlyHandManMove("x_plain_wall_kick", 2, 0, 37, "Garou Boot-Blast Push Kick (Knockback)",
                           {{9, 12, 0x2u}}, {{0, 5, 1.22f}, {5, 9, 1.42f}, {9, 13, 0.75f}, {13, 28, 1.20f}},
                           {{0, 5, 1.60f}, {5, 9, 1.85f}, {9, 13, 1.05f}, {13, 28, 1.55f}},
                           {{7, 0x001cu}}, 16, 21, 9);
            addGodlyHandManMove("dn_sq_low_uppercut", 3, 0, 84, "Earth-Shovel Left Uppercut (Launcher)",
                           {{10, 13, 0x1u}}, {{0, 6, 1.18f}, {6, 10, 1.45f}, {10, 15, 0.72f}, {15, 34, 1.20f}},
                           {{0, 6, 1.55f}, {6, 10, 1.85f}, {10, 15, 1.00f}, {15, 34, 1.55f}},
                           {{8, 0x001cu}}, 19, 25, 10);
            addGodlyHandManMove("dn_tri_charged_punch", 4, 0, 85, "Serious Series: Charged Death Cannon",
                           {{16, 20, 0x1u}}, {{0, 13, 1.15f}, {13, 16, 1.55f}, {16, 22, 0.65f}, {22, 46, 1.22f}},
                           {{0, 13, 1.50f}, {13, 16, 1.95f}, {16, 22, 0.95f}, {22, 46, 1.60f}},
                           {{14, 0x0019u}}, 26, 33, 16,
                           {{4, 9, 0x00000080u}, {12, 16, 0x00000200u}});
            addGodlyHandManMove("dn_x_low_chop", 5, 0, 52, "Sonic Low-Lunge Karate Sweep (Trip/KD)",
                           {{12, 16, 0x1u}}, {{0, 7, 1.22f}, {7, 12, 1.42f}, {12, 17, 0.74f}, {17, 34, 1.20f}},
                           {{0, 7, 1.60f}, {7, 12, 1.85f}, {12, 17, 1.02f}, {17, 34, 1.55f}},
                           {{10, 0x0017u}}, 20, 26, 12);

            // Forward (BRAND NEW UNIQUE Up+Tri & Up+X!) & Dash (Dash+Sq / Dash+Tri / Dash+X)
            addGodlyHandManMove("up_tri_meteor_hammer", 6, 0, 60, "Jumping Meteor Double-Slam (Up+Tri)",
                           {{11, 15, 0x1u}}, {{0, 7, 1.22f}, {7, 11, 1.48f}, {11, 16, 0.68f}, {16, 32, 1.22f}},
                           {{0, 7, 1.60f}, {7, 11, 1.90f}, {11, 16, 0.95f}, {16, 32, 1.60f}},
                           {{9, 0x0019u}}, 19, 25, 11);
            addGodlyHandManMove("up_x_palm_cannon", 7, 0, 39, "Shockwave Rising Palm Cannon (Up+X)",
                           {{10, 14, 0x1u}}, {{0, 6, 1.25f}, {6, 10, 1.45f}, {10, 14, 0.72f}, {14, 28, 1.22f}},
                           {{0, 6, 1.65f}, {6, 10, 1.90f}, {10, 14, 1.00f}, {14, 28, 1.60f}},
                           {{8, 0x0016u}}, 16, 21, 10);
            addGodlyHandManMove("dash_sq_523", 8, 0, 13, "Superman Comet Dash Punch (Dash+Sq)",
                           {{11, 16, 0x1u}}, {{0, 6, 1.25f}, {6, 11, 1.45f}, {11, 17, 0.78f}, {17, 38, 1.22f}},
                           {{0, 6, 1.65f}, {6, 11, 1.85f}, {11, 17, 1.05f}, {17, 38, 1.60f}},
                           {{9, 0x0018u}}, 19, 25, 11);
            addGodlyHandManMove("dash_tri_390", 9, 0, 60, "Freight-Train Shoulder Ram (Dash+Tri)",
                           {{12, 25, 0x1u}}, {{0, 8, 1.25f}, {8, 25, 1.18f}, {25, 52, 1.25f}},
                           {{0, 8, 1.65f}, {8, 25, 1.55f}, {25, 52, 1.65f}},
                           {{10, 0x0019u}}, 28, 37, 12);
            addGodlyHandManMove("dash_x_525", 10, 0, 39, "Dust-Skimming Diving Cut (Dash+X)",
                           {{9, 15, 0x1u}}, {{0, 5, 1.25f}, {5, 9, 1.45f}, {9, 15, 0.76f}, {15, 33, 1.22f}},
                           {{0, 5, 1.65f}, {5, 9, 1.85f}, {9, 15, 1.05f}, {15, 33, 1.60f}},
                           {{7, 0x001cu}}, 17, 23, 9);

            // All non-combo pl00.dat slot MOT overrides (unarmed locomotion, 4 dodges, hit reactions,
            // stun, KD, get-up, KO, L2 taunt, open O, stomp, dash fallback, ALL 25 Roulette MOTs, R2 Serious Mode!)
            // Preserves 100% of Capcom's original SEQ\0 logic -> zero softlocks!
            // IMPORTANT: Exclude carry/hold slots 208 (hold-box idle), 210 (hold-box walk),
            // 212 (hold-box walk-back), and 298 (hold-box run) so carrying boxes/barrels/props
            // keeps Capcom's authentic arms-raised carry animations on GodlyHandMan's 32-bone rig!
            static const char *const kExcludedSlotNames[] = {
                "sq1_normal_jab", "sq2_normal_straight", "sq3_normal_hook", "sq4_normal_uppercut",
                "sq5_short_consecutive", "sq6_slightly_serious", "tri_serious_headbutt",
                "x_plain_wall_kick", "dn_sq_low_uppercut", "dn_tri_charged_punch", "dn_x_low_chop",
                "up_tri_meteor_hammer", "up_x_palm_cannon",
                "idle_208", "walk_210", "walk_back_212",
            };
            auto isExcludedSlot = [&](const char *nm) -> bool {
                for (const char *c : kExcludedSlotNames)
                    if (std::strcmp(nm, c) == 0)
                        return true;
                return false;
            };
            for (size_t i = 0; i < motCount; ++i)
            {
                const auto &em = motTbl[i];
                if (isExcludedSlot(em.name) || !em.data || em.size < 32u)
                    continue;
                SlotMotOverride ov{};
                ov.pl00Slot = em.pl00Slot;
                ov.flags = em.flags;
                ov.label = em.name;
                ov.motData.assign(em.data, em.data + em.size);
                out.slotMotOverrides.push_back(std::move(ov));
            }
            // State 10 (L2 Taunt) alternates between pl00[139] and pl00[551] -> bind BOTH to GodlyHandMan's deadpan 'OK.' taunt!
            if (const EmbeddedGodlyHandManMot *taunt = FindGodlyHandManMotByName("taunt_139"))
            {
                SlotMotOverride ov2{};
                ov2.pl00Slot = 551u;
                ov2.flags = taunt->flags;
                ov2.label = "taunt_551_ok";
                ov2.motData.assign(taunt->data, taunt->data + taunt->size);
                out.slotMotOverrides.push_back(std::move(ov2));
            }
            // State 0 (Unarmed Idle) alternates via RNG into Gene's 4 boxing-guard bored fidgets (167, 169, 171, 173);
            // deduplicated pointer -> 0 extra PS2 RAM bytes, keeps GodlyHandMan 100% in deadpan hands-low idle!
            // NOTE: Do NOT override 208, 218, 234, or 576 — those are held-box & held-weapon idle animations!
            if (const EmbeddedGodlyHandManMot *idle = FindGodlyHandManMotByName("idle_09"))
            {
                static constexpr uint16_t kExtraIdleSlots[] = {167u, 169u, 171u, 173u};
                for (uint16_t sl : kExtraIdleSlots)
                {
                    SlotMotOverride ovi{};
                    ovi.pl00Slot = sl;
                    ovi.flags = idle->flags;
                    ovi.label = "idle_fidget_godly_hand_man";
                    ovi.motData.assign(idle->data, idle->data + idle->size);
                    out.slotMotOverrides.push_back(std::move(ovi));
                }
            }
            // State 9 (Right Stick UP in-place front duck/weave: pl00[158, 160, 162]) ->
            // GodlyHandMan zero-rootZ in-place weave (pl00[158] is added in the loop above; deduplicate 160 & 162, 0 extra bytes).
            // Never bind 158/160/162 to dodge_duck_17, which carries pl00[17]'s +2.99m forward dash!
            if (const EmbeddedGodlyHandManMot *weave = FindGodlyHandManMotByName("dodge_weave_158"))
            {
                static constexpr uint16_t kWeaveSlots[] = {160u, 162u};
                for (uint16_t sl : kWeaveSlots)
                {
                    SlotMotOverride ovd{};
                    ovd.pl00Slot = sl;
                    ovd.flags = weave->flags;
                    ovd.label = "dodge_weave_godly_hand_man";
                    ovd.motData.assign(weave->data, weave->data + weave->size);
                    out.slotMotOverrides.push_back(std::move(ovd));
                }
            }
            return true;
        }

        // Builds Vex (Demon Summoner) — self-contained DLC character with custom PS2 TM3+SCR/MDB,
        // live 3-bone obsidian-crimson cloak physics (b29..b31 on b2), 16 unique occult martial-arts
        // combat moves with 3-tier Sakuga SEQ\0, 4 unique idle fidgets, 4-way Shadow-Phase dodges,
        // dedicated summon_chant, 2 L2 taunts, R2 Demon-Lord Unleash, ALL Special Actions
        // (Pummel/Spank/Suplex/Knee/Slam/Stomp/Finishers), and all 25 custom Summoner Roulettes!
        bool PopulateSummonerAssets(NativeCharacterAssets &out)
        {
            size_t tm3Sz = 0, scrSz = 0, motCount = 0;
            const uint8_t *tm3Ptr = GetSummonerTm3Data(tm3Sz);
            const uint8_t *scrPtr = GetSummonerScrData(scrSz);
            const EmbeddedSummonerMot *motTbl = GetSummonerMotTable(motCount);
            if (!tm3Ptr || tm3Sz < 0x100u || !scrPtr || scrSz < 0x100u || !motTbl || motCount == 0u)
                return false;

            out.tm3Data.assign(tm3Ptr, tm3Ptr + tm3Sz);
            out.mdData.assign(scrPtr, scrPtr + scrSz);
            out.scrNodeCount = ReadU16LE(out.mdData.data() + 8);
            out.boneCount = 32;
            out.minVertexY = -0.003f;
            out.maxVertexY = 1.880f;
            out.moveset.clear();
            out.circleGags.clear();
            out.slotMotOverrides.clear();

            auto addVexMove = [&](const char *motName,
                                  uint8_t cid, uint8_t step, uint16_t baseSkill,
                                  const char *label,
                                  const std::vector<HitWindow> &hits,
                                  const std::vector<SpeedSeg> &normSpd,
                                  const std::vector<SpeedSeg> &unlSpd,
                                  const std::vector<std::pair<uint16_t, uint16_t>> &seList,
                                  uint16_t cancel10, uint16_t walk20, uint16_t aimEnd,
                                  const std::vector<HitWindow> &extraFlags = {}) {
                const EmbeddedSummonerMot *em = FindSummonerMotByName(motName);
                if (!em || !em->data || em->size < 32u)
                {
                    out.moveset.push_back(MakeGapFillMove(cid, step, baseSkill, label));
                    return;
                }
                NativeMoveEntry e{};
                e.comboId = cid;
                e.comboStep = step;
                e.baseSkillId = baseSkill;
                e.usesNativeMot = true;
                e.label = label;
                e.motData.assign(em->data, em->data + em->size);
                e.motData[7] = 0u; // One-shot playback
                e.seqData = SynthesizeGodlyHandManSeq(em->frames, hits, {}, seList, cancel10, walk20, aimEnd, extraFlags);
                e.seqDataNormal = SynthesizeGodlyHandManSeq(em->frames, hits, normSpd, seList, cancel10, walk20, aimEnd, extraFlags);
                e.seqDataUnleashed = SynthesizeGodlyHandManSeq(em->frames, hits, unlSpd, seList, cancel10, walk20, aimEnd, extraFlags);
                out.moveset.push_back(std::move(e));
            };

            // Full 6-hit Square bespoke Demon-Tamer chain (unlocked from Stage 1!)
            addVexMove("sq1_claw_slash_l", 0, 0, 0, "Snap Back-Knuckle Fist R",
                       {{6, 9, 0x2u}}, {{0, 5, 1.38f}, {5, 9, 0.86f}, {9, 22, 1.30f}},
                       {{0, 5, 1.80f}, {5, 9, 1.18f}, {9, 22, 1.72f}},
                       {{5, 0x0018u}}, 9, 14, 7);
            addVexMove("sq2_hellseal_palm_r", 0, 1, 4, "Whipping Crescent Kick L",
                       {{8, 11, 0x1u}}, {{0, 7, 1.36f}, {7, 11, 0.82f}, {11, 24, 1.28f}},
                       {{0, 7, 1.78f}, {7, 11, 1.12f}, {11, 24, 1.68f}},
                       {{7, 0x0014u}}, 11, 16, 9);
            addVexMove("sq3_obsidian_backfist", 0, 2, 10, "Demon-Arm Cross Hook L [Demon Arm]",
                       {{9, 12, 0x2u}}, {{0, 8, 1.34f}, {8, 13, 0.80f}, {13, 28, 1.28f}},
                       {{0, 8, 1.75f}, {8, 13, 1.10f}, {13, 28, 1.68f}},
                       {{8, 0x0017u}}, 13, 20, 10);
            addVexMove("sq4_abyssal_launcher", 0, 3, 39, "Hellfire Demon Launcher R [Fire Launch]",
                       {{11, 14, 0x1u}}, {{0, 6, 1.25f}, {6, 11, 1.46f}, {11, 15, 0.72f}, {15, 30, 1.24f}},
                       {{0, 6, 1.65f}, {6, 11, 1.90f}, {11, 15, 1.02f}, {15, 30, 1.60f}},
                       {{9, 0x0016u}}, 16, 22, 11);
            addVexMove("sq5_five_seal_flurry", 0, 4, 3, "Abyssal 5-Hit Fist-Kick Blitz",
                       {{5, 7, 0x2u}, {10, 12, 0x1u}, {15, 17, 0x2u}, {20, 22, 0x1u}, {25, 29, 0x2u}},
                       {{3, 24, 1.52f}, {24, 30, 0.78f}, {30, 40, 1.28f}},
                       {{0, 25, 1.95f}, {25, 30, 1.16f}, {30, 40, 1.68f}},
                       {{4, 0x0018u}, {9, 0x0014u}, {14, 0x0018u}, {19, 0x0014u}, {24, 0x001cu}},
                       29, 34, 26);
            addVexMove("sq6_soul_breaker", 0, 5, 60, "Demon-Arm Cataclysm Cleave [Fire Finisher]",
                       {{12, 15, 0x1u}}, {{0, 9, 1.18f}, {9, 12, 1.48f}, {12, 17, 0.68f}, {17, 36, 1.26f}},
                       {{0, 9, 1.58f}, {9, 12, 1.88f}, {12, 17, 0.96f}, {17, 36, 1.62f}},
                       {{10, 0x0016u}}, 19, 25, 12);

            // Neutral Tri / X & Down + Sq / Tri / X
            //   - Neutral Tri (slot 1): Hellfire Demon-Fang Launcher L [Fire Launch] (skill 39)
            //   - Neutral X   (slot 2): 360 Spinning Back-Heel Kick [Knockback] (skill 37)
            //   - Down + Sq   (slot 3): Twin-Fist Hell-Breaker [GUARD BREAK!] (skill 49 -> Capcom rx=0x2d true Guard Breaker!)
            addVexMove("dn_sq_underworld_rip", 1, 0, 39, "Hellfire Demon-Fang Launcher L [Fire Launch]",
                       {{10, 13, 0x1u}}, {{0, 6, 1.22f}, {6, 10, 1.48f}, {10, 15, 0.72f}, {15, 34, 1.24f}},
                       {{0, 6, 1.60f}, {6, 10, 1.88f}, {10, 15, 1.02f}, {15, 34, 1.58f}},
                       {{8, 0x001cu}}, 18, 24, 10);
            addVexMove("x_shadow_crescent_kick", 2, 0, 37, "360 Spinning Back-Heel Kick [Knockback]",
                       {{9, 12, 0x2u}}, {{0, 5, 1.26f}, {5, 9, 1.46f}, {9, 13, 0.74f}, {13, 28, 1.24f}},
                       {{0, 5, 1.65f}, {5, 9, 1.88f}, {9, 13, 1.05f}, {13, 28, 1.58f}},
                       {{7, 0x001cu}}, 15, 20, 9);
            addVexMove("tri_guard_shatter", 3, 0, 49, "Twin-Fist Hell-Breaker [Guard Break]",
                       {{10, 13, 0x1u}}, {{0, 6, 1.22f}, {6, 10, 1.48f}, {10, 14, 0.72f}, {14, 30, 1.24f}},
                       {{0, 6, 1.60f}, {6, 10, 1.88f}, {10, 14, 1.02f}, {14, 30, 1.58f}},
                       {{8, 0x001cu}}, 16, 21, 10);
            addVexMove("dn_tri_hellgate_blast", 4, 0, 85, "Charged Infernal Demon Haymaker [Demon Arm]",
                       {{16, 20, 0x1u}}, {{0, 13, 1.18f}, {13, 16, 1.58f}, {16, 22, 0.65f}, {22, 46, 1.24f}},
                       {{0, 13, 1.55f}, {13, 16, 1.98f}, {16, 22, 0.96f}, {22, 46, 1.62f}},
                       {{14, 0x0019u}}, 25, 32, 16,
                       {{4, 9, 0x00000080u}, {12, 16, 0x00000200u}});
            addVexMove("dn_x_shadow_sweep", 5, 0, 52, "Shadow Breakdance Low Sweep [Trip/KD]",
                       {{12, 16, 0x1u}}, {{0, 7, 1.25f}, {7, 12, 1.45f}, {12, 17, 0.74f}, {17, 34, 1.24f}},
                       {{0, 7, 1.64f}, {7, 12, 1.88f}, {12, 17, 1.02f}, {17, 34, 1.58f}},
                       {{10, 0x0017u}}, 19, 25, 12);

            // Forward (Up+Tri / Up+X) & Dash (Dash+Sq / Dash+Tri / Dash+X)
            addVexMove("up_tri_abyssal_meteor", 6, 0, 60, "Airborne Demon-Fang Dive Fist (Up+Tri)",
                       {{11, 15, 0x1u}}, {{0, 7, 1.25f}, {7, 11, 1.50f}, {11, 16, 0.68f}, {16, 32, 1.24f}},
                       {{0, 7, 1.64f}, {7, 11, 1.92f}, {11, 16, 0.96f}, {16, 32, 1.62f}},
                       {{9, 0x0019u}}, 18, 24, 11);
            addVexMove("up_x_soul_lance", 7, 0, 39, "Blazing Dragon Knee Launch [Fire Launch]",
                       {{10, 14, 0x1u}}, {{0, 6, 1.28f}, {6, 10, 1.48f}, {10, 14, 0.72f}, {14, 28, 1.24f}},
                       {{0, 6, 1.68f}, {6, 10, 1.92f}, {10, 14, 1.02f}, {14, 28, 1.62f}},
                       {{8, 0x0016u}}, 15, 20, 10);
            addVexMove("dash_sq_phantom_lunge", 8, 0, 13, "Wraith Sliding Fist (Dash+Sq)",
                       {{11, 16, 0x1u}}, {{0, 6, 1.28f}, {6, 11, 1.48f}, {11, 17, 0.78f}, {17, 38, 1.25f}},
                       {{0, 6, 1.68f}, {6, 11, 1.88f}, {11, 17, 1.06f}, {17, 38, 1.62f}},
                       {{9, 0x0018u}}, 18, 24, 11);
            addVexMove("dash_tri_demon_reap", 9, 0, 60, "Demon-Arm Tornado Cleave (Dash+Tri)",
                       {{12, 25, 0x1u}}, {{0, 8, 1.28f}, {8, 25, 1.20f}, {25, 52, 1.26f}},
                       {{0, 8, 1.68f}, {8, 25, 1.58f}, {25, 52, 1.68f}},
                       {{10, 0x0019u}}, 27, 36, 12);
            addVexMove("dash_x_shadow_slide", 10, 0, 52, "Low Shadow Slide Kick (Dash+X)",
                       {{9, 15, 0x1u}}, {{0, 5, 1.28f}, {5, 9, 1.48f}, {9, 15, 0.76f}, {15, 33, 1.25f}},
                       {{0, 5, 1.68f}, {5, 9, 1.88f}, {9, 15, 1.06f}, {15, 33, 1.62f}},
                       {{7, 0x001cu}}, 16, 22, 9);

            // Bind all non-combo slot MOT overrides (locomotion, 4 unique idle fidgets, 4-way dodges,
            // pummels 422/424/426, spanks 511/513/515, special finishers 555/557/565/569/596,
            // open O 113/104, stomps 119/121/128, both taunts 139/551, unleash 3/5, flinch/stun/kd/ko,
            // and all 25 Summoner Roulettes!).
            static const char *const kExcludedVexSlots[] = {
                "sq1_claw_slash_l", "sq2_hellseal_palm_r", "sq3_obsidian_backfist",
                "sq4_abyssal_launcher", "sq5_five_seal_flurry", "sq6_soul_breaker",
                "tri_guard_shatter", "x_shadow_crescent_kick", "dn_sq_underworld_rip",
                "dn_tri_hellgate_blast", "dn_x_shadow_sweep", "up_tri_abyssal_meteor",
                "up_x_soul_lance", "circle_suplex", "circle_knee", "circle_slam",
                "summon_chant",
            };
            auto isExcludedVex = [&](const char *nm) -> bool {
                for (const char *c : kExcludedVexSlots)
                    if (std::strcmp(nm, c) == 0)
                        return true;
                return false;
            };
            for (size_t i = 0; i < motCount; ++i)
            {
                const auto &em = motTbl[i];
                if (isExcludedVex(em.name) || !em.data || em.size < 32u || em.pl00Slot == 0u)
                    continue;
                SlotMotOverride ov{};
                ov.pl00Slot = em.pl00Slot;
                ov.flags = em.flags;
                ov.label = em.name;
                ov.motData.assign(em.data, em.data + em.size);
                out.slotMotOverrides.push_back(std::move(ov));
            }
            // Right-stick UP weave slots 160 & 162 share dodge_weave_158 (deduplicated -> 0 extra RAM!)
            if (const EmbeddedSummonerMot *weave = FindSummonerMotByName("dodge_weave_158"))
            {
                for (uint16_t sl : {uint16_t(160u), uint16_t(162u)})
                {
                    SlotMotOverride ovd{};
                    ovd.pl00Slot = sl;
                    ovd.flags = weave->flags;
                    ovd.label = "dodge_weave_vex";
                    ovd.motData.assign(weave->data, weave->data + weave->size);
                    out.slotMotOverrides.push_back(std::move(ovd));
                }
            }
            // Dedicated virtual slot 0xFF01u holds Vex's authored summon_chant MOT in the DLC partition!
            if (const EmbeddedSummonerMot *chant = FindSummonerMotByName("summon_chant"))
            {
                SlotMotOverride ovc{};
                ovc.pl00Slot = 0xff01u;
                ovc.flags = 0u;
                ovc.label = "summon_chant";
                ovc.motData.assign(chant->data, chant->data + chant->size);
                out.slotMotOverrides.push_back(std::move(ovc));
            }

            // Contextual stunned-enemy Circle (O) special grabs (Suplex, Demon Knee, Hell-Gate Slam)
            static const std::pair<const char *, const char *> kVexCircleGrabs[] = {
                {"circle_suplex", "Abyssal Demon Suplex"},
                {"circle_knee",   "Hell-Seal Knee Rush"},
                {"circle_slam",   "Hell-Gate Earth Slam"},
            };
            for (const auto &cg : kVexCircleGrabs)
            {
                if (const EmbeddedSummonerMot *em = FindSummonerMotByName(cg.first))
                {
                    if (em->data && em->size >= 32u)
                    {
                        CircleGagEntry g{};
                        g.kind = 0u;
                        g.label = cg.second;
                        g.motData.assign(em->data, em->data + em->size);
                        out.circleGags.push_back(std::move(g));
                    }
                }
            }
            return true;
        }

        void PopulateMoveset(CharacterModel model,
                             const IsoArchiveIndex &idx,
                             const std::vector<uint8_t> &pl00Dat,
                             const std::vector<uint8_t> *em20Dat,
                             const std::vector<uint8_t> *em7eDat,
                             const std::vector<uint8_t> *ema2Dat,
                             std::vector<NativeMoveEntry> &out,
                             std::vector<CircleGagEntry> &outGags)
        {
            out.clear();
            outGags.clear();
            auto addNativeOrFallback = [&](const std::vector<uint8_t> *srcDat,
                                           uint32_t motSlot, uint32_t seqSlot,
                                           uint8_t cid, uint8_t step,
                                           uint16_t baseSkill, float spd,
                                           const char *lbl) {
                NativeMoveEntry e{};
                if (srcDat && ExtractEnemyMove(*srcDat, motSlot, seqSlot, cid, step, baseSkill, spd, lbl, e))
                {
                    out.push_back(std::move(e));
                }
                else
                {
                    out.push_back(MakeGapFillMove(cid, step, baseSkill, lbl));
                }
            };

            if (model == CharacterModel::TownCitizen)
            {
                PopulateTownCitizenMoveset(idx, pl00Dat, ema2Dat, out, outGags);
                return;
            }
            else if (model == CharacterModel::GreenDemon)
            {
                std::vector<uint8_t> em21Dat;
                const bool hasEm21 = ReadAfsBlob(idx, "em/em21.dat", em21Dat);
                // Square 6-hit feral blade combo (native em20/em21 blade slashes!)
                addNativeOrFallback(em20Dat, 1801, 1802, 0, 0, 1,  1.40f, "Demon Slash L (em20)");
                addNativeOrFallback(em20Dat, 1803, 1804, 0, 1, 5,  1.40f, "Demon Slash R (em20)");
                addNativeOrFallback(em20Dat, 1837, 1838, 0, 2, 18, 1.35f, "Twin Blade Cross (em20)");
                addNativeOrFallback(em20Dat, 1819, 1820, 0, 3, 35, 1.30f, "Cyclone Blade Spin (em20)");
                addNativeOrFallback(em20Dat, 1846, 1847, 0, 4, 44, 1.50f, "4-Hit Berserk Flurry (em20)");
                addNativeOrFallback(em20Dat, 1808, 1809, 0, 5, 38, 1.35f, "Blade Cleave Finisher (em20)");
                // Neutral Tri / Cross
                addNativeOrFallback(em20Dat, 1840, 1841, 1, 0, 61, 1.40f, "Execution Lunge (Tri)");
                addNativeOrFallback(hasEm21 ? &em21Dat : em20Dat, hasEm21 ? 18 : 1891, hasEm21 ? 19 : 1892,
                                    2, 0, 45, 1.40f, "Green Blade Rush (X)");
                // Down + Sq / Tri / X
                addNativeOrFallback(em20Dat, 1832, 1833, 3, 0, 39, 1.40f, "Rising Demon Rip (Down+Sq)");
                addNativeOrFallback(em20Dat, 1808, 1809, 4, 0, 31, 1.35f, "Blade Guard Crush (Down+Tri)");
                addNativeOrFallback(em20Dat, 1843, 1844, 5, 0, 52, 1.40f, "Low Blade Sweep (Down+X)");
                // Up + Tri / X
                addNativeOrFallback(hasEm21 ? &em21Dat : em20Dat, hasEm21 ? 18 : 1840, hasEm21 ? 19 : 1841,
                                    6, 0, 61, 1.42f, "Green Blade Charge (Up+Tri)");
                addNativeOrFallback(em20Dat, 1819, 1820, 7, 0, 35, 1.38f, "Cyclone Blade Spin (Up+X)");
                // Dash + Sq / Tri / X
                addNativeOrFallback(em20Dat, 1840, 1841, 8, 0, 61, 1.45f, "Execution Dash Lunge (Dash+Sq)");
                addNativeOrFallback(em20Dat, 1846, 1847, 9, 0, 60, 1.50f, "Berserk Blade Rampage (Dash+Tri)");
                addNativeOrFallback(hasEm21 ? &em21Dat : em20Dat, hasEm21 ? 18 : 1891, hasEm21 ? 19 : 1892,
                                    10, 0, 39, 1.42f, "Feral Blade Launch (Dash+X)");
            }
            else if (model == CharacterModel::PurpleDemon)
            {
                // Square 6-hit arcane claw combo (native em20 claw attacks!)
                addNativeOrFallback(em20Dat, 1803, 1804, 0, 0, 1,  1.40f, "Demon Claw R (em20)");
                addNativeOrFallback(em20Dat, 1801, 1802, 0, 1, 5,  1.40f, "Demon Claw L (em20)");
                addNativeOrFallback(em20Dat, 1837, 1838, 0, 2, 19, 1.35f, "Rapid Twin Claws (em20)");
                addNativeOrFallback(em20Dat, 1832, 1833, 0, 3, 24, 1.35f, "Overhead Claw Rip (em20)");
                addNativeOrFallback(em20Dat, 1843, 1844, 0, 4, 54, 1.35f, "Sweeping Backhand (em20)");
                addNativeOrFallback(em20Dat, 1897, 1898, 0, 5, 48, 1.40f, "Demon Power Smash (em20)");
                // Neutral Tri / Cross
                addNativeOrFallback(em20Dat, 1895, 1896, 1, 0, 60, 1.45f, "Crushing Demon Slam (Tri)");
                addNativeOrFallback(em20Dat, 1891, 1892, 2, 0, 56, 1.40f, "Charging Claw Strike (X)");
                // Down + Sq / Tri / X
                addNativeOrFallback(em20Dat, 1832, 1833, 3, 0, 39, 1.40f, "Arcane Uppercut Rip (Down+Sq)");
                addNativeOrFallback(em20Dat, 1895, 1896, 4, 0, 31, 1.42f, "Guard-Shatter Slam (Down+Tri)");
                addNativeOrFallback(em20Dat, 1843, 1844, 5, 0, 52, 1.40f, "Low Sweeping Backhand (Down+X)");
                // Up + Tri / X
                addNativeOrFallback(em20Dat, 1891, 1892, 6, 0, 56, 1.42f, "Forward Claw Rush (Up+Tri)");
                addNativeOrFallback(em20Dat, 1897, 1898, 7, 0, 48, 1.42f, "Arcane Power Smash (Up+X)");
                // Dash + Sq / Tri / X
                addNativeOrFallback(em20Dat, 1891, 1892, 8, 0, 56, 1.45f, "Charging Claw Lunge (Dash+Sq)");
                addNativeOrFallback(em20Dat, 1895, 1896, 9, 0, 60, 1.45f, "Cataclysm Arcane Slam (Dash+Tri)");
                addNativeOrFallback(em20Dat, 1837, 1838, 10, 0, 39, 1.42f, "Twin Claw Launcher (Dash+X)");
            }
            else if (model == CharacterModel::RedDemon)
            {
                // Square 6-hit brute spiked demon combo
                addNativeOrFallback(em20Dat, 1808, 1809, 0, 0, 2,  1.40f, "Brute Cleave (em20)");
                addNativeOrFallback(em20Dat, 1832, 1833, 0, 1, 6,  1.35f, "Crushing Swipe (em20)");
                addNativeOrFallback(em20Dat, 1837, 1838, 0, 2, 19, 1.35f, "1-2 Brutal Combo (em20)");
                addNativeOrFallback(em20Dat, 1843, 1844, 0, 3, 25, 1.35f, "Heavy Sweep (em20)");
                addNativeOrFallback(em20Dat, 1846, 1847, 0, 4, 44, 1.45f, "4-Hit Demon Rampage (em20)");
                addNativeOrFallback(em20Dat, 1895, 1896, 0, 5, 61, 1.40f, "Cataclysm Slam (em20)");
                // Neutral Tri / Cross
                addNativeOrFallback(em20Dat, 1897, 1898, 1, 0, 60, 1.40f, "Red Demon Haymaker (Tri)");
                addNativeOrFallback(em20Dat, 1840, 1841, 2, 0, 56, 1.40f, "Bull Rush Cleave (X)");
                // Down + Sq / Tri / X
                addNativeOrFallback(em20Dat, 1832, 1833, 3, 0, 49, 1.38f, "Rising Brute Launch (Down+Sq)");
                addNativeOrFallback(em20Dat, 1895, 1896, 4, 0, 31, 1.40f, "Cataclysm Guard Crush (Down+Tri)");
                addNativeOrFallback(em20Dat, 1843, 1844, 5, 0, 52, 1.38f, "Brute Low Sweep (Down+X)");
                // Up + Tri / X
                addNativeOrFallback(em20Dat, 1840, 1841, 6, 0, 56, 1.42f, "Horned Bull Charge (Up+Tri)");
                addNativeOrFallback(em20Dat, 1897, 1898, 7, 0, 60, 1.42f, "Heavy Brute Haymaker (Up+X)");
                // Dash + Sq / Tri / X
                addNativeOrFallback(em20Dat, 1840, 1841, 8, 0, 61, 1.45f, "Bull Rush Cleave (Dash+Sq)");
                addNativeOrFallback(em20Dat, 1846, 1847, 9, 0, 60, 1.48f, "4-Hit Rampage Charge (Dash+Tri)");
                addNativeOrFallback(em20Dat, 1897, 1898, 10, 0, 49, 1.42f, "Brute Uppercut Smash (Dash+X)");
            }
            else if (model == CharacterModel::Azel)
            {
                // Square 6-hit Devil Hand boss martial arts from em7e.dat!
                addNativeOrFallback(em7eDat, 74,  75,  0, 0, 2,  1.15f, "Devil Hand Jab (em7e)");
                addNativeOrFallback(em7eDat, 80,  81,  0, 1, 6,  1.15f, "Devil Straight (em7e)");
                addNativeOrFallback(em7eDat, 102, 103, 0, 2, 19, 1.15f, "Azel Rapid 1-2 (em7e)");
                addNativeOrFallback(em7eDat, 130, 131, 0, 3, 44, 1.15f, "Devil Triple Strike (em7e)");
                addNativeOrFallback(em7eDat, 95,  96,  0, 4, 65, 1.25f, "5-Hit Devil Rush (em7e)");
                addNativeOrFallback(em7eDat, 118, 119, 0, 5, 61, 1.20f, "Devil Hand Blowaway (em7e)");
                // Neutral Tri / Cross
                addNativeOrFallback(em7eDat, 86,  87,  1, 0, 59, 1.15f, "Azel Power Hook (Tri)");
                addNativeOrFallback(em7eDat, 109, 110, 2, 0, 56, 1.20f, "Devil Lunge Kick (X)");
                // Down + Sq / Tri / X
                addNativeOrFallback(em7eDat, 86,  87,  3, 0, 39, 1.20f, "Devil Rising Hook (Down+Sq)");
                addNativeOrFallback(em7eDat, 118, 119, 4, 0, 31, 1.20f, "Devil Guard Breaker (Down+Tri)");
                out.push_back(MakeGapFillMove(5, 0, 52, "Low Devil Sweep (Down+X)"));
                // Up + Tri / X
                addNativeOrFallback(em7eDat, 109, 110, 6, 0, 56, 1.22f, "Devil Lunging Kick (Up+Tri)");
                addNativeOrFallback(em7eDat, 130, 131, 7, 0, 44, 1.20f, "Devil Triple Rush (Up+X)");
                // Dash + Sq / Tri / X
                addNativeOrFallback(em7eDat, 109, 110, 8, 0, 61, 1.25f, "Devil Dash Kick (Dash+Sq)");
                addNativeOrFallback(em7eDat, 95,  96,  9, 0, 60, 1.28f, "5-Hit Devil Blitz (Dash+Tri)");
                addNativeOrFallback(em7eDat, 118, 119, 10, 0, 39, 1.22f, "Devil Uppercut Blow (Dash+X)");
            }
            else if (model == CharacterModel::StickmanInk ||
                     model == CharacterModel::StickmanWhite ||
                     model == CharacterModel::StickmanNeon)
            {
                // Stickman curated fast martial-arts brawler loadout + custom authored directional/dash moves!
                out.push_back(MakeGapFillMove(0, 0, 2,  "Fast Jab (brawler)"));
                out.push_back(MakeGapFillMove(0, 1, 6,  "Power Straight (brawler)"));
                out.push_back(MakeGapFillMove(0, 2, 19, "Double Flash Strike (brawler)"));
                out.push_back(MakeGapFillMove(0, 3, 43, "Triple Flurry (brawler)"));
                out.push_back(MakeGapFillMove(0, 4, 65, "Spinning 3-Hit Kick (brawler)"));
                out.push_back(MakeGapFillMove(0, 5, 38, "Flying Finisher Kick (brawler)"));
                out.push_back(MakeGapFillMove(1, 0, 59, "Heavy Power Blow (Tri)"));
                out.push_back(MakeGapFillMove(2, 0, 39, "High Launcher Uppercut (X)"));
                out.push_back(MakeGapFillMove(3, 0, 49, "Ducking Uppercut (Down+Sq)"));
                out.push_back(MakeGapFillMove(4, 0, 30, "Guard Breaker (Down+Tri)"));
                out.push_back(MakeGapFillMove(5, 0, 52, "Low Sweeping Kick (Down+X)"));
                PopulateStickmanDirectionalMoves(pl00Dat, out);
            }
        }

        // ------------------------------------------------------------------
        // Asset Cache & Async Preload Manager
        // ------------------------------------------------------------------
        std::mutex g_isoMutex;
        std::string g_isoPath;
        IsoArchiveIndex g_index;
        std::vector<uint8_t> g_pl00Cache;
        std::vector<BoneDef> g_pl00Bones;
        bool g_origRouletteCacheReady = false;
        std::array<std::vector<uint8_t>, 31u> g_origRouletteCache;
        std::atomic<int> g_em20DatState{0}; // 0=idle, 1=loading, 2=ready, -1=failed
        std::vector<uint8_t> g_em20DatCache;

        struct CachedSlot
        {
            std::atomic<int> state{0}; // 0=idle, 1=loading, 2=ready, -1=failed
            NativeCharacterAssets assets;
        };
        CachedSlot g_slots[static_cast<int>(CharacterModel::Count)];

        bool EnsureIndexAndPl00Locked()
        {
            if (g_isoPath.empty())
                return false;
            if (!g_index.valid || g_index.isoPath != g_isoPath)
            {
                if (!BuildIsoArchiveIndex(g_isoPath, g_index))
                {
                    std::fprintf(stderr, "[char-mod] FAILED to index ISO: %s\n", g_isoPath.c_str());
                    std::fflush(stderr);
                    return false;
                }
                g_pl00Cache.clear();
                g_pl00Bones.clear();
            }
            if (g_pl00Cache.empty())
            {
                if (!ReadAfsBlob(g_index, "pl/pl00.dat", g_pl00Cache) ||
                    !ExtractPl00Bones(g_pl00Cache, g_pl00Bones))
                {
                    std::fprintf(stderr, "[char-mod] FAILED to extract pl/pl00.dat bones\n");
                    std::fflush(stderr);
                    return false;
                }
            }
            return true;
        }

        bool BuildCharacterAssets(CharacterModel model, NativeCharacterAssets &out)
        {
            out = NativeCharacterAssets{};
            out.model = model;
            out.name = CharacterModelName(model);
            out.authenticScale = CharacterModelAuthenticScale(model);
            out.hidePlayerCoat = (model != CharacterModel::Gene);

            // Embedded self-contained native PS2 DLC characters (Godly Hand Man, Vex)!
            if (model == CharacterModel::GodlyHandMan ||
                model == CharacterModel::Summoner)
            {
                const bool ok = (model == CharacterModel::GodlyHandMan)
                                    ? PopulateGodlyHandManAssets(out)
                                    : PopulateSummonerAssets(out);
                if (!ok)
                    return false;
                out.valid = true;
                std::fprintf(stderr,
                             "[char-mod] loaded native assets: %s (id=%d) tm3=%zuB md=%zuB nodes=%d bones=%d "
                             "y=[%.4f,%.4f] scale=%.2fx moves=%zu slotOverrides=%zu circleGrabs=%zu\n",
                             out.name.c_str(), static_cast<int>(model),
                             out.tm3Data.size(), out.mdData.size(),
                             out.scrNodeCount, out.boneCount,
                             out.minVertexY, out.maxVertexY, out.authenticScale,
                             out.moveset.size(), out.slotMotOverrides.size(), out.circleGags.size());
                std::fflush(stderr);
                return true;
            }

            IsoArchiveIndex localIdx;
            std::vector<uint8_t> localPl00;
            std::vector<BoneDef> localBones;
            {
                std::lock_guard<std::mutex> lk(g_isoMutex);
                if (!EnsureIndexAndPl00Locked())
                    return false;
                localIdx = g_index;
                localPl00 = g_pl00Cache;
                localBones = g_pl00Bones;
            }

            if (model == CharacterModel::Gene)
            {
                DatSlice tm3{}, md{};
                if (!GetDatSlice(localPl00, 0u, tm3) || !GetDatSlice(localPl00, 1u, md))
                    return false;
                out.tm3Data.assign(localPl00.data() + tm3.offset, localPl00.data() + tm3.offset + tm3.size);
                out.mdData.assign(localPl00.data() + md.offset, localPl00.data() + md.offset + md.size);
                out.scrNodeCount = ReadU16LE(out.mdData.data() + 8);
                out.boneCount = 32;
                out.minVertexY = 0.0f;
                out.maxVertexY = 1.85f;
                out.valid = true;
            }
            else if (model == CharacterModel::StickmanInk ||
                     model == CharacterModel::StickmanWhite ||
                     model == CharacterModel::StickmanNeon)
            {
                if (!BuildWhiteSolidTm3(localPl00, out.tm3Data))
                    return false;
                if (!BuildNativeStickmanScr(localBones, model, out.mdData, out.minVertexY, out.maxVertexY))
                    return false;
                out.scrNodeCount = 1;
                out.boneCount = 32;
                PopulateMoveset(model, localIdx, localPl00, nullptr, nullptr, nullptr, out.moveset, out.circleGags);
                out.valid = true;
            }
            else if (model == CharacterModel::GreenDemon ||
                     model == CharacterModel::PurpleDemon ||
                     model == CharacterModel::RedDemon)
            {
                std::vector<uint8_t> em20Dat;
                if (!ReadAfsBlob(localIdx, "em/em20.dat", em20Dat))
                {
                    std::fprintf(stderr, "[char-mod] FAILED to read em/em20.dat from ISO\n");
                    return false;
                }
                uint32_t tm3Slot = 12u, mdSlot = 13u;
                const int *remap = nullptr;
                static constexpr int kRedDemonRemap[36] = {
                    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17,
                    18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28,
                    // Red Demon b29..35 -> their exact zero-offset parents!
                    1, 2, 7, 13, 17, 18, 22};
                if (model == CharacterModel::PurpleDemon)
                {
                    tm3Slot = 10u; mdSlot = 11u;
                }
                else if (model == CharacterModel::RedDemon)
                {
                    tm3Slot = 14u; mdSlot = 15u;
                    remap = kRedDemonRemap;
                }

                DatSlice tm3Slice{};
                if (!GetDatSlice(em20Dat, tm3Slot, tm3Slice))
                    return false;
                out.tm3Data.assign(em20Dat.data() + tm3Slice.offset,
                                   em20Dat.data() + tm3Slice.offset + tm3Slice.size);
                if (!BuildNormalizedDemonScr(em20Dat, mdSlot, localBones, remap,
                                             out.mdData, out.scrNodeCount, out.minVertexY, out.maxVertexY))
                {
                    std::fprintf(stderr, "[char-mod] FAILED to normalize SCR/MDB for %s\n", out.name.c_str());
                    return false;
                }
                out.boneCount = 32;
                PopulateMoveset(model, localIdx, localPl00, &em20Dat, nullptr, nullptr, out.moveset, out.circleGags);
                out.valid = true;
            }
            else if (model == CharacterModel::Azel)
            {
                std::vector<uint8_t> em7eDat;
                if (!ReadAfsBlob(localIdx, "em/em7e.dat", em7eDat))
                {
                    std::fprintf(stderr, "[char-mod] FAILED to read em/em7e.dat from ISO\n");
                    return false;
                }
                DatSlice tm3{}, md{};
                if (!GetDatSlice(em7eDat, 0u, tm3) || !GetDatSlice(em7eDat, 1u, md))
                    return false;
                out.tm3Data.assign(em7eDat.data() + tm3.offset, em7eDat.data() + tm3.offset + tm3.size);
                out.mdData.assign(em7eDat.data() + md.offset, em7eDat.data() + md.offset + md.size);
                out.scrNodeCount = ReadU16LE(out.mdData.data() + 8);
                out.boneCount = 32;
                out.minVertexY = 0.0f;
                out.maxVertexY = 1.85f;
                PopulateMoveset(model, localIdx, localPl00, nullptr, &em7eDat, nullptr, out.moveset, out.circleGags);
                out.valid = true;
            }
            else if (model == CharacterModel::TownCitizen)
            {
                std::vector<uint8_t> ema2Dat;
                if (!ReadAfsBlob(localIdx, "em/ema2.dat", ema2Dat))
                {
                    std::fprintf(stderr, "[char-mod] FAILED to read em/ema2.dat from ISO\n");
                    return false;
                }
                static constexpr int kTownCitizenRemap[36] = {
                    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17,
                    18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28,
                    // ema2 bone 29 has parent=4 (head) -> remap cleanly onto bone 4!
                    4, 4, 4, 4, 4, 4, 4};
                DatSlice tm3Slice{};
                if (!GetDatSlice(ema2Dat, 0u, tm3Slice))
                    return false;
                out.tm3Data.assign(ema2Dat.data() + tm3Slice.offset,
                                   ema2Dat.data() + tm3Slice.offset + tm3Slice.size);
                if (!BuildNormalizedDemonScr(ema2Dat, 1u, localBones, kTownCitizenRemap,
                                             out.mdData, out.scrNodeCount, out.minVertexY, out.maxVertexY))
                {
                    std::fprintf(stderr, "[char-mod] FAILED to normalize SCR/MDB for %s\n", out.name.c_str());
                    return false;
                }
                out.boneCount = 32;
                PopulateMoveset(model, localIdx, localPl00, nullptr, nullptr, &ema2Dat, out.moveset, out.circleGags);
                out.valid = true;
            }

            if (out.valid)
            {
                int nativeMoves = 0, gapMoves = 0;
                for (const auto &m : out.moveset)
                {
                    if (m.usesNativeMot) ++nativeMoves;
                    else ++gapMoves;
                }
                std::fprintf(stderr,
                             "[char-mod] loaded native assets: %s (id=%d) tm3=%zuB md=%zuB nodes=%d bones=%d "
                             "y=[%.3f,%.3f] scale=%.2fx height=%.2fm moves=%d(native=%d,gap=%d) circleGags=%zu\n",
                             out.name.c_str(), static_cast<int>(model),
                             out.tm3Data.size(), out.mdData.size(),
                             out.scrNodeCount, out.boneCount,
                             out.minVertexY, out.maxVertexY, out.authenticScale,
                             (out.maxVertexY - out.minVertexY) * out.authenticScale,
                             static_cast<int>(out.moveset.size()), nativeMoves, gapMoves,
                             out.circleGags.size());
                std::fflush(stderr);
            }
            return out.valid;
        }
    } // namespace

    const DlcCharacterDescriptor &GetDlcCharacterDescriptor(CharacterModel model)
    {
        static const DlcCharacterDescriptor kTable[static_cast<int>(CharacterModel::Count)] = {
            {CharacterModel::Gene,          "gene",       "Gene (Original)",           1.00f, false, false, false, false, false},
            {CharacterModel::StickmanInk,   "stick_ink",  "Stickman (Ink)",            1.00f, true,  true,  false, true,  false},
            {CharacterModel::StickmanWhite, "stick_wht",  "Stickman (White)",          1.00f, true,  true,  false, true,  false},
            {CharacterModel::StickmanNeon,  "stick_neon", "Stickman (Neon)",           1.00f, true,  true,  false, true,  false},
            {CharacterModel::GreenDemon,    "em20_grn",   "Green Demon",               1.20f, true,  true,  false, true,  false},
            {CharacterModel::PurpleDemon,   "em20_prp",   "Purple Demon",              1.20f, true,  true,  false, true,  false},
            {CharacterModel::RedDemon,      "em20_red",   "Red Demon",                 1.20f, true,  true,  false, true,  false},
            {CharacterModel::Azel,          "em7e_azel",  "Azel (Devil Hand)",         1.05f, true,  true,  false, true,  false},
            {CharacterModel::TownCitizen,   "ema2_cit",   "Town Citizen (Gag Fighter)",1.00f, true,  true,  false, true,  false},
            {CharacterModel::GodlyHandMan,  "dlc_ghm",    "Godly Hand Man",            1.00f, true,  true,  true,  true,  true },
            {CharacterModel::Summoner,      "dlc_vex",    "Vex (Demon Summoner)",      1.00f, true,  true,  true,  true,  true },
        };
        const int idx = static_cast<int>(model);
        if (idx >= 0 && idx < static_cast<int>(CharacterModel::Count))
            return kTable[idx];
        return kTable[0];
    }

    const char *CharacterModelName(CharacterModel model)
    {
        return GetDlcCharacterDescriptor(model).displayName;
    }

    float CharacterModelAuthenticScale(CharacterModel model)
    {
        return GetDlcCharacterDescriptor(model).authenticScale;
    }

    bool IsoModelGetOrigRouletteTm2(uint32_t coreUsaSubIdx, uint8_t *outBuf, size_t bufSize)
    {
        if (coreUsaSubIdx >= 31u || !outBuf || bufSize < 9280u)
            return false;
        std::lock_guard<std::mutex> lk(g_isoMutex);
        if (!g_origRouletteCacheReady)
        {
            if (!EnsureIndexAndPl00Locked())
                return false;
            std::vector<uint8_t> coreUsa;
            bool ok = ReadAfsBlob(g_index, "etc/core_usa.bin", coreUsa) ||
                      ReadAfsBlob(g_index, "core_usa.bin", coreUsa);
            if (!ok)
            {
                for (const auto &kv : g_index.pathToAfsIdx)
                {
                    if (kv.first.size() >= 12u &&
                        kv.first.compare(kv.first.size() - 12u, 12u, "core_usa.bin") == 0)
                    {
                        ok = ReadAfsBlob(g_index, kv.first, coreUsa);
                        if (ok)
                            break;
                    }
                }
            }
            if (!ok || coreUsa.size() < 0x1000u)
                return false;
            const uint32_t subCnt = ReadU32LE(coreUsa.data());
            if (subCnt < 31u || subCnt > 64u)
                return false;
            for (uint32_t i = 0; i < 31u; ++i)
            {
                const uint32_t off = ReadU32LE(coreUsa.data() + 4u + i * 4u);
                if (off < 0x80u || static_cast<size_t>(off) + 9280u > coreUsa.size() ||
                    std::memcmp(coreUsa.data() + off, "TIM2", 4) != 0)
                {
                    return false;
                }
                g_origRouletteCache[i].assign(coreUsa.data() + off, coreUsa.data() + off + 9280u);
            }
            g_origRouletteCacheReady = true;
            std::fprintf(stderr, "[char-mod] cached 31 pristine Gene Roulette TIM2 plaques from ISO core_usa.bin\n");
            std::fflush(stderr);
        }
        if (g_origRouletteCache[coreUsaSubIdx].size() != 9280u)
            return false;
        std::memcpy(outBuf, g_origRouletteCache[coreUsaSubIdx].data(), 9280u);
        return true;
    }

    const std::vector<uint8_t> *IsoModelGetEm20Dat(bool triggerAsyncPreload)
    {
        const int st = g_em20DatState.load(std::memory_order_acquire);
        if (st == 2)
            return &g_em20DatCache;
        if (st == -1 || !triggerAsyncPreload)
            return nullptr;
        int expected = 0;
        if (g_em20DatState.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
        {
            std::thread([]() {
                IsoArchiveIndex localIdx;
                {
                    std::lock_guard<std::mutex> lk(g_isoMutex);
                    if (!EnsureIndexAndPl00Locked())
                    {
                        g_em20DatState.store(0, std::memory_order_release);
                        return;
                    }
                    localIdx = g_index;
                }
                std::vector<uint8_t> blob;
                if (ReadAfsBlob(localIdx, "em/em20.dat", blob) && blob.size() > 0x10000u)
                {
                    g_em20DatCache = std::move(blob);
                    g_em20DatState.store(2, std::memory_order_release);
                    std::fprintf(stderr, "[char-mod] cached raw em/em20.dat from ISO (%zu B) for instant demon summoning\n",
                                 g_em20DatCache.size());
                    std::fflush(stderr);
                }
                else
                {
                    g_em20DatState.store(-1, std::memory_order_release);
                }
            }).detach();
        }
        return nullptr;
    }

    bool IsoModelReadAfsFile(const char *afsPath, std::vector<uint8_t> &outBlob)
    {
        outBlob.clear();
        if (!afsPath || !*afsPath)
            return false;
        std::string norm;
        norm.reserve(std::strlen(afsPath));
        for (const char *p = afsPath; *p; ++p)
        {
            char c = (*p == '\\') ? '/' : *p;
            if (norm.empty() && c == '/')
                continue;
            norm.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
        if (norm.empty())
            return false;

        IsoArchiveIndex localIdx;
        {
            std::lock_guard<std::mutex> lk(g_isoMutex);
            if (!EnsureIndexAndPl00Locked())
                return false;
            localIdx = g_index;
        }
        if (ReadAfsBlob(localIdx, norm, outBlob))
            return true;
        // Fallback suffix match (handles paths with/without leading subdirectory)
        for (const auto &kv : localIdx.pathToAfsIdx)
        {
            if (kv.first.size() >= norm.size() &&
                kv.first.compare(kv.first.size() - norm.size(), norm.size(), norm) == 0 &&
                (kv.first.size() == norm.size() || kv.first[kv.first.size() - norm.size() - 1] == '/'))
            {
                return ReadAfsBlob(localIdx, kv.first, outBlob);
            }
        }
        return false;
    }

    void IsoModelSetIsoPath(const char *path)
    {
        if (!path || !*path)
            return;
        {
            std::lock_guard<std::mutex> lk(g_isoMutex);
            if (g_isoPath == path)
                return;
            g_isoPath = path;
            g_index = IsoArchiveIndex{};
            g_pl00Cache.clear();
            g_pl00Bones.clear();
            g_origRouletteCacheReady = false;
            for (auto &v : g_origRouletteCache)
                v.clear();
            g_em20DatState.store(0, std::memory_order_release);
            g_em20DatCache.clear();
            for (auto &slot : g_slots)
                slot.state.store(0, std::memory_order_release);
            std::fprintf(stderr, "[char-mod] ISO path configured: %s\n", g_isoPath.c_str());
            std::fflush(stderr);
        }
        // Always preload pristine Gene (TM3+MD) asynchronously so healing legacy save states is instant.
        IsoModelPreloadAsync(CharacterModel::Gene);
    }

    void IsoModelPreloadAsync(CharacterModel model)
    {
        const int idx = static_cast<int>(model);
        if (idx < 0 || idx >= static_cast<int>(CharacterModel::Count))
            return;
        int expected = 0;
        if (!g_slots[idx].state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
            return;
        std::thread([idx, model]() {
            NativeCharacterAssets built;
            if (BuildCharacterAssets(model, built))
            {
                g_slots[idx].assets = std::move(built);
                g_slots[idx].state.store(2, std::memory_order_release);
            }
            else
            {
                g_slots[idx].state.store(-1, std::memory_order_release);
            }
        }).detach();
    }

    const NativeCharacterAssets *IsoModelGetAssets(CharacterModel model, bool allowSyncLoad)
    {
        const int idx = static_cast<int>(model);
        if (idx < 0 || idx >= static_cast<int>(CharacterModel::Count))
            return nullptr;
        const int st = g_slots[idx].state.load(std::memory_order_acquire);
        if (st == 2)
            return &g_slots[idx].assets;
        if (st == -1)
            return nullptr;
        if (allowSyncLoad)
        {
            int expected = 0;
            if (g_slots[idx].state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
            {
                NativeCharacterAssets built;
                if (BuildCharacterAssets(model, built))
                {
                    g_slots[idx].assets = std::move(built);
                    g_slots[idx].state.store(2, std::memory_order_release);
                    return &g_slots[idx].assets;
                }
                g_slots[idx].state.store(-1, std::memory_order_release);
                return nullptr;
            }
            // Another thread is loading; spin briefly up to 2s if sync was explicitly requested
            for (int w = 0; w < 200; ++w)
            {
                const int cur = g_slots[idx].state.load(std::memory_order_acquire);
                if (cur == 2)
                    return &g_slots[idx].assets;
                if (cur == -1)
                    return nullptr;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return nullptr;
        }
        IsoModelPreloadAsync(model);
        return nullptr;
    }
} // namespace pcsx2gs

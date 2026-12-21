//===- MSFBuilder.h - MSF Directory & Metadata Builder ----------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef LLVM_DEBUGINFO_MSF_MSFBUILDER_H
#define LLVM_DEBUGINFO_MSF_MSFBUILDER_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/BinaryStream.h"
#include "llvm/Support/Compiler.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileSystem.h"
#include <thread>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <utility>
#include <vector>

namespace llvm {
namespace msf {

/// The file an MSF is written to: a temporary file next to the final path,
/// renamed to it on commit(). Writes go through a buffer per thread that
/// coalesces consecutive writes and is flushed with positional writes, so
/// several threads can write different streams at once, nothing is mapped,
/// and the memory in use stays at the buffers. (Except on Windows, where the
/// buffers are flushed into a mapping of the file: see write().)
class MSFOutputStream : public WritableBinaryStream {
public:
  LLVM_ABI static Expected<std::unique_ptr<MSFOutputStream>>
  create(StringRef Path, uint64_t Size, uint32_t BlockSize);
  LLVM_ABI ~MSFOutputStream() override;

  llvm::endianness getEndian() const override {
    return llvm::endianness::little;
  }
  LLVM_ABI Error readBytes(uint64_t Offset, uint64_t Size,
                           ArrayRef<uint8_t> &Buffer) override;
  LLVM_ABI Error readLongestContiguousChunk(uint64_t Offset,
                                            ArrayRef<uint8_t> &Buffer) override;
  uint64_t getLength() override { return Size.load(std::memory_order_relaxed); }
  LLVM_ABI Error writeBytes(uint64_t Offset, ArrayRef<uint8_t> Data) override;
  /// Flushes everything and moves the file to its final path.
  LLVM_ABI Error commit() override;
  /// Sets the size: what writes may reach while streams are still being
  /// added and written (see MSFBuilder::openOutput()), and the file's size
  /// once commit() is done.
  LLVM_ABI Error setSize(uint64_t NewSize);
  /// A hash of the whole file as written so far: the xxh3 of the xxh3s of
  /// its blocks (computed as the blocks are written; blocks nothing wrote
  /// count as zero).
  LLVM_ABI Expected<uint64_t> hashContents();

  struct WriteBuffer;

private:
  MSFOutputStream(sys::fs::TempFile File, std::string Path,
                  uint32_t BlockSize);
  std::error_code write(ArrayRef<uint8_t> Data, uint64_t Offset);
  std::error_code read(MutableArrayRef<uint8_t> Data, uint64_t Offset);
  Error mapFile(uint64_t NewSize);
  void unmapFile();
  WriteBuffer &threadBuffer();
  Error flush(WriteBuffer &B, bool Final);
  Error flushAll();
  void hashBlocks(uint64_t Offset, ArrayRef<uint8_t> Data);
  void startWriteback();
  void stopWriteback();

  // The temporary file; its FD stays open until commit() renames it.
  sys::fs::TempFile File;
  std::string Path;
  std::atomic<uint64_t> Size;
  // Windows: see mapFile(). `Mapped` is the newest view.
  std::vector<void *> Views;
  [[maybe_unused]] uint64_t MappedSize = 0;
  std::atomic<uint8_t *> Mapped{nullptr};
  uint32_t BlockSize;
  uint64_t Id;
  std::mutex Mu;
  std::vector<std::unique_ptr<WriteBuffer>> Buffers;
  std::error_code FirstError;
  // See hashContents(). The arrays only grow in setSize(), which takes the
  // lock exclusively. A block written by more than one thread (a stream
  // written in pieces) is hashed at the end, from the file: `Deferred`.
  std::shared_mutex HashMu;
  std::vector<uint64_t> BlockHashes;
  std::unique_ptr<std::atomic<uint8_t>[]> BlockHashed;
  std::mutex DeferredMu;
  std::vector<uint64_t> Deferred;
  // See startWriteback().
  std::thread WritebackThread;
  std::condition_variable WritebackCV;
  bool StopWriteback = false;
};

struct MSFLayout;

class MSFBuilder {
public:
  /// Create a new `MSFBuilder`.
  ///
  /// \param BlockSize The internal block size used by the PDB file.  See
  /// isValidBlockSize() for a list of valid block sizes.
  ///
  /// \param MinBlockCount Causes the builder to reserve up front space for
  /// at least `MinBlockCount` blocks.  This is useful when using `MSFBuilder`
  /// to read an existing MSF that you want to write back out later.  The
  /// original MSF file's SuperBlock contains the exact number of blocks used
  /// by the file, so is a good hint as to how many blocks the new MSF file
  /// will contain.  Furthermore, it is actually necessary in this case.  To
  /// preserve stability of the file's layout, it is helpful to try to keep
  /// all streams mapped to their original block numbers.  To ensure that this
  /// is possible, space for all blocks must be allocated beforehand so that
  /// streams can be assigned to them.
  ///
  /// \param CanGrow Whether operations may increase the block count after
  /// initial preallocation. When false, requests for blocks beyond the
  /// preallocated range or for more free blocks than remain return an error.
  ///
  /// \returns an llvm::Error if the block size is invalid or the initial block
  /// count, including any reserved Free Page Map blocks, is too large.
  LLVM_ABI static Expected<MSFBuilder> create(BumpPtrAllocator &Allocator,
                                              uint32_t BlockSize,
                                              uint32_t MinBlockCount = 0,
                                              bool CanGrow = true);

  /// Request the block map to be at a specific block address.  This is useful
  /// when editing a MSF and you want the layout to be as stable as possible.
  LLVM_ABI Error setBlockMapAddr(uint32_t Addr);
  LLVM_ABI Error setDirectoryBlocksHint(ArrayRef<uint32_t> DirBlocks);
  LLVM_ABI void setFreePageMap(uint32_t Fpm);
  LLVM_ABI void setUnknown1(uint32_t Unk1);

  /// Add a stream to the MSF file with the given size, occupying the given
  /// list of blocks.  This is useful when reading a MSF file and you want a
  /// particular stream to occupy the original set of blocks.  If the given
  /// blocks are already allocated, outside the preallocated range when
  /// `CanGrow` is false, or insufficient or excessive for the given stream
  /// size, this function will return an Error.
  LLVM_ABI Expected<uint32_t> addStream(uint32_t Size,
                                        ArrayRef<uint32_t> Blocks);

  /// Add a stream to the MSF file with the given size, occupying any available
  /// blocks that the builder decides to use.  This is useful when building a
  /// new PDB file from scratch and you don't care what blocks a stream occupies
  /// but you just want it to work.
  LLVM_ABI Expected<uint32_t> addStream(uint32_t Size);

  /// Update the size of an existing stream.  This will allocate or deallocate
  /// blocks as needed to match the requested size.  This can fail if `CanGrow`
  /// was set to false when initializing the `MSFBuilder`.
  LLVM_ABI Error setStreamSize(uint32_t Idx, uint32_t Size);

  /// Get the total number of streams in the MSF layout.  This should return 1
  /// for every call to `addStream`.
  LLVM_ABI uint32_t getNumStreams() const;

  /// Get the size of a stream by index.
  LLVM_ABI uint32_t getStreamSize(uint32_t StreamIdx) const;

  /// Get the list of blocks allocated to a particular stream.
  LLVM_ABI ArrayRef<uint32_t> getStreamBlocks(uint32_t StreamIdx) const;
  uint32_t getBlockSize() const { return BlockSize; }

  /// Get the total number of blocks that will be allocated to actual data in
  /// this MSF file.
  LLVM_ABI uint32_t getNumUsedBlocks() const;

  /// Get the total number of blocks that exist in the MSF file but are not
  /// allocated to any valid data.
  LLVM_ABI uint32_t getNumFreeBlocks() const;

  /// Get the total number of blocks in the MSF file.  In practice this is equal
  /// to `getNumUsedBlocks() + getNumFreeBlocks()`.
  LLVM_ABI uint32_t getTotalBlockCount() const;

  /// Check whether a particular block is allocated or free.
  LLVM_ABI bool isBlockFree(uint32_t Idx) const;

  /// Finalize the layout and build the headers and structures that describe the
  /// MSF layout and can be written directly to the MSF file.
  LLVM_ABI Expected<MSFLayout> generateLayout();

  /// Write the MSF layout to the underlying file.
  LLVM_ABI Expected<std::unique_ptr<MSFOutputStream>> commit(StringRef Path,
                                                             MSFLayout &Layout);

  /// Opens the output file ahead of commit(). A stream added after this can
  /// be written to the file right away (its blocks are final as soon as it
  /// is added), while other streams are still being added; commit() then
  /// writes the rest into the same file.
  LLVM_ABI Error openOutput(StringRef Path);
  MSFOutputStream *getOutput() const { return Output.get(); }
  /// Drops an output opened by openOutput() that will not be committed; its
  /// temporary file is removed.
  void discardOutput() { Output.reset(); }

  BumpPtrAllocator &getAllocator() { return Allocator; }

private:
  MSFBuilder(uint32_t BlockSize, BumpPtrAllocator &Allocator);

  // Grow to the requested size and leave at least MinNewFreeBlocks newly free.
  Error growFreeBlocks(uint64_t MinBlockCount, uint32_t MinNewFreeBlocks = 0);
  Error allocateBlocks(uint32_t NumBlocks, MutableArrayRef<uint32_t> Blocks);
  void freeBlock(uint32_t Block);
  uint32_t computeDirectoryByteSize() const;

  using BlockList = std::vector<uint32_t>;

  BumpPtrAllocator &Allocator;

  bool IsGrowable = true;
  uint32_t FreePageMap;
  uint32_t Unknown1 = 0;
  uint32_t BlockSize;
  uint32_t BlockMapAddr;
  BitVector FreeBlocks;
  // No block below this one is free (see allocateBlocks()).
  uint32_t FirstFreeBlock = 0;
  // See openOutput().
  std::unique_ptr<MSFOutputStream> Output;
  std::vector<uint32_t> DirectoryBlocks;
  std::vector<std::pair<uint32_t, BlockList>> StreamData;
};

} // end namespace msf
} // end namespace llvm

#endif // LLVM_DEBUGINFO_MSF_MSFBUILDER_H

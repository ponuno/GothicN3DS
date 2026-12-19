#pragma once

#include <cstdint>
#include <memory>

namespace zenkit { class Read; }

namespace PortEngine {

// A seekable stream that can open a sub-range of the same backing file as a
// new independent reader. Used to keep GOTHIC.DAT bytecode file-backed instead
// of copying multi-megabyte code buffers into the console heap.
class RangeReadable {
  public:
    virtual ~RangeReadable() = default;
    virtual std::unique_ptr<zenkit::Read> openRange(std::uint64_t offset, std::uint64_t size) const = 0;
  };

}

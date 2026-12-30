#pragma once

#include <Tempest/Color>
#include <Tempest/Painter>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace zenkit { class DaedalusVm; }

/// The authors of the game as a text that moves up: a file .STXT (CoM 2.0, the plugin zCredits shows it in the original engine).
/// The tags of a file: [format=], [columns=], [card=], [font=], [color=], [image=], [background=], [space=], [music=], [track=].
class Credits final {
  public:
    explicit Credits(std::string_view text);

    /// draws the moment `time` (milliseconds from the start)
    void paint(Tempest::Painter& p, int w, int h, uint64_t time);
    bool isFinished() const { return finished; }

    /// the file .STXT that a menu of the scripts shows (its BACKWORLD), empty when it is another menu
    static std::string fileOfMenu(zenkit::DaedalusVm& vm, std::string_view menu);
    static bool        isCreditsFile(std::string_view name);

  private:
    enum Kind : uint8_t { Text, Image, Space, Page, Background, Music, Track, CardBegin, CardEnd };
    struct Entry {
      Kind               kind    = Text;
      std::string        text;             // the text, or the name of the texture, of the music, of the sound
      std::string        font;
      Tempest::Color     color   = Tempest::Color(1.f);
      Tempest::AlignFlag align   = Tempest::AlignHCenter;
      int                columns = 1;
      int                column  = 0;
      int                value   = 0;      // the height of a space, the place of a card (of 8192)
      };
    struct Slide {
      size_t   begin = 0, end = 0;         // the entries
      int      card  = -1;                 // the place of a card that does not move
      uint64_t time  = 0;                  // its length
      int      height = 0;
      };

    void     parse(std::string_view text);
    void     layout(int w, int h);
    int      heightOf(const Entry& e, int w, int h) const;
    float    scaleOf(int h) const;
    void     start(size_t slide);

    std::vector<Entry>  entries;
    std::vector<Slide>  slides;
    size_t              started    = 0;    // the slides whose music and background have begun
    std::string         background;
    int                 lw = 0, lh = 0;
    bool                finished   = false;
  };

#ifndef AM29_LV160_H
#define AM29_LV160_H

#include <cstdint>
#include <cstring>

// AMD Am29LV160BB in x16 mode. Command addresses below are word addresses.
class Am29Lv160 {
   public:
    static constexpr unsigned kSize = 2u << 20;
    enum class State : uint8_t {
        array, unlock1, unlock2, id, query, idQuery, program, erase, erase1, erase2,
        bypass, bypassProgram, bypassExit, programError, bypassError
    };

    State state{State::array};
    bool dirty{false};

    bool ReadSpecial(unsigned address, uint16_t& value) const {
        const unsigned word = address >> 1;
        switch (state) {
            case State::id:
                switch (word & 0xff) {
                    case 0: value = 0x0001; break;
                    case 1: value = 0x2249; break;
                    case 2: value = 0x0000; break;
                    default: value = 0xffff; break;
                }
                return true;
            case State::query:
            case State::idQuery:
                value = Cfi(word);
                return true;
            case State::programError:
            case State::bypassError:
                value = errorData;
                return true;
            default:
                return false;
        }
    }

    void Write(unsigned address, uint16_t data, uint16_t* words) {
        const unsigned word = address >> 1;
        const unsigned command = data & 0xff;
        const unsigned offset = word & 0x7ff;
        if (state == State::program || state == State::bypassProgram) {
            const bool bypass = state == State::bypassProgram;
            const uint16_t programmed = words[word] & data;
            dirty |= words[word] != programmed;
            words[word] = programmed;
            if (programmed == data) {
                state = bypass ? State::bypass : State::array;
            } else {
                // DQ5 signals failure and DQ7 stays inverted until reset.
                errorData = ((data ^ 0x80) & 0x80) | 0x20;
                state = bypass ? State::bypassError : State::programError;
            }
            return;
        }
        if (command == 0xf0) {
            state = state == State::idQuery ? State::id :
                    state == State::bypassError ? State::bypass : State::array;
            return;
        }

        switch (state) {
            case State::array:
            case State::id:
                if (word == 0x55 && command == 0x98)
                    state = state == State::id ? State::idQuery : State::query;
                else if (state == State::array && offset == 0x555 && command == 0xaa)
                    state = State::unlock1;
                break;
            case State::unlock1:
                state = offset == 0x2aa && command == 0x55 ? State::unlock2 : State::array;
                break;
            case State::unlock2:
                state = State::array;
                if (offset != 0x555) break;
                switch (command) {
                    case 0x90: state = State::id; break;
                    case 0xa0: state = State::program; break;
                    case 0x80: state = State::erase; break;
                    case 0x20: state = State::bypass; break;
                }
                break;
            case State::erase:
                state = offset == 0x555 && command == 0xaa ? State::erase1 : State::array;
                break;
            case State::erase1:
                state = offset == 0x2aa && command == 0x55 ? State::erase2 : State::array;
                break;
            case State::erase2:
                state = State::array;
                if (command == 0x10 && offset == 0x555) {
                    std::memset(words, 0xff, kSize);
                    dirty = true;
                } else if (command == 0x30) {
                    EraseSector(address, words);
                }
                break;
            case State::bypass:
                if (command == 0xa0) state = State::bypassProgram;
                else if (command == 0x90) state = State::bypassExit;
                break;
            case State::bypassExit:
                state = command == 0x00 ? State::array : State::bypass;
                break;
            default:
                break;
        }
    }

    uint16_t errorData{0};

   private:
    void EraseSector(unsigned address, uint16_t* words) {
        // Bottom boot block has 16, 8, 8 and 32 KiB sectors, then 64 KiB sectors.
        const unsigned size = address < 0x4000 ? 0x4000 :
                              address < 0x8000 ? 0x2000 :
                              address < 0x10000 ? 0x8000 : 0x10000;
        std::memset(words + (address & ~(size - 1)) / 2, 0xff, size);
        dirty = true;
    }

    static uint16_t Cfi(unsigned word) {
        // Identification, interface and erase-region tables from the AMD datasheet.
        constexpr uint8_t geometry[] = {
            'Q', 'R', 'Y', 2, 0, 0x40, 0, 0, 0, 0, 0,
            0x27, 0x36, 0, 0, 4, 0, 10, 0, 5, 0, 4, 0,
            21, 2, 0, 0, 0, 4,
            0, 0, 0x40, 0, 1, 0, 0x20, 0, 0, 0, 0x80, 0, 30, 0, 0, 1
        };
        // Immediate erases, with no sector protection or suspend window.
        constexpr uint8_t extended[] = {'P', 'R', 'I', '1', '0', 0, 0, 0, 0, 0, 0, 0, 0};
        if (word >= 0x10 && word < 0x10 + sizeof(geometry)) return geometry[word - 0x10];
        if (word >= 0x40 && word < 0x40 + sizeof(extended)) return extended[word - 0x40];
        return 0;
    }
};

#endif

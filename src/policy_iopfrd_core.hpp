/*
  ISC License

  Copyright (c) 2026, Antonio SJ Musumeci <trapexit@spawn.link>

  Permission to use, copy, modify, and/or distribute this software for any
  purpose with or without fee is hereby granted, provided that the above
  copyright notice and this permission notice appear in all copies.

  THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
  WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
  MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
  ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
  WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
  ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
  OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
*/

#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace IOPFRDCore
{
  struct Candidate
  {
    std::string path;
    uint64_t    spaceavail;
    std::size_t open_count;
    std::size_t index;
  };

  // Selects one candidate from `candidates_`:
  // 1. Restrict to candidates with the minimum `open_count` (IO first).
  // 2. Choose among those tied at `min_count` with probability
  //    `spaceavail / sum(spaceavail)` (exact `pfrd` space factor).
  //    If `sum(spaceavail) == 0`, pick uniformly at random among the ties.
  // Returns false if `candidates_` is empty.
  template<typename RandFn>
  bool
  select(const std::vector<Candidate> &candidates_,
         RandFn                      &&rand64_,
         std::size_t                  *chosen_idx_)
  {
    if(candidates_.empty())
      return false;

    std::size_t min_count = std::numeric_limits<std::size_t>::max();
    for(const auto &c : candidates_)
      {
        if(c.open_count < min_count)
          min_count = c.open_count;
      }

    uint64_t    total_avail = 0;
    std::size_t tie_count   = 0;
    for(const auto &c : candidates_)
      {
        if(c.open_count == min_count)
          {
            total_avail += c.spaceavail;
            tie_count++;
          }
      }

    if(total_avail > 0)
      {
        const uint64_t threshold = rand64_(total_avail);
        uint64_t       acc       = 0;
        for(const auto &c : candidates_)
          {
            if(c.open_count != min_count)
              continue;
            acc += c.spaceavail;
            if(threshold < acc)
              {
                *chosen_idx_ = c.index;
                return true;
              }
          }
      }
    else if(tie_count > 0)
      {
        std::size_t pick = static_cast<std::size_t>(rand64_(tie_count));
        for(const auto &c : candidates_)
          {
            if(c.open_count != min_count)
              continue;
            if(pick == 0)
              {
                *chosen_idx_ = c.index;
                return true;
              }
            pick--;
          }
      }

    *chosen_idx_ = candidates_.front().index;
    return true;
  }
}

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

#include "policy_iopfrd.hpp"
#include "policy_iopfrd_core.hpp"

#include "errno.hpp"
#include "fs_info.hpp"
#include "policies.hpp"
#include "policy_error.hpp"
#include "rnd.hpp"
#include "state.hpp"

#include <string>
#include <unordered_map>
#include <vector>

static
std::unordered_map<std::string,std::size_t>
_count_open_files_by_branch()
{
  std::unordered_map<std::string,std::size_t> counts;

  state.open_files.cvisit_all(
    [&counts](const auto &v_)
    {
      if(v_.second.fi != nullptr)
        counts[v_.second.fi->branch.path]++;
    });

  return counts;
}

static
int
_create(const Branches::Ptr  &branches_,
        const fs::path       &fusepath_,
        std::vector<Branch*> &paths_)
{
  int rv;
  int err;
  fs::info_t info;
  std::vector<Branch*> eligible_branches;
  std::vector<IOPFRDCore::Candidate> candidates;

  (void)fusepath_;
  const auto open_counts = ::_count_open_files_by_branch();

  err = ENOENT;
  for(auto &branch : *branches_)
    {
      if(branch.ro_or_nc())
        error_and_continue(err,EROFS);
      rv = fs::info(branch.path,&info);
      if(rv < 0)
        error_and_continue(err,ENOENT);
      if(info.readonly)
        error_and_continue(err,EROFS);
      if(info.spaceavail < branch.minfreespace())
        error_and_continue(err,ENOSPC);

      std::size_t open_count = 0;
      auto it = open_counts.find(branch.path);
      if(it != open_counts.end())
        open_count = it->second;

      const std::size_t idx = eligible_branches.size();
      eligible_branches.push_back(&branch);
      candidates.push_back({branch.path,info.spaceavail,open_count,idx});
    }

  if(candidates.empty())
    return -err;

  std::size_t chosen_idx = 0;
  if(!IOPFRDCore::select(candidates,
                         [](const uint64_t n_) { return RND::rand64(n_); },
                         &chosen_idx))
    return -err;

  paths_.emplace_back(eligible_branches[chosen_idx]);

  return 0;
}

int
Policy::IOPFRD::Action::operator()(const Branches::Ptr  &branches_,
                                   const fs::path       &fusepath_,
                                   std::vector<Branch*> &paths_) const
{
  return Policies::Action::eppfrd(branches_,fusepath_,paths_);
}

int
Policy::IOPFRD::Create::operator()(const Branches::Ptr  &branches_,
                                   const fs::path       &fusepath_,
                                   std::vector<Branch*> &paths_) const
{
  return ::_create(branches_,fusepath_,paths_);
}

int
Policy::IOPFRD::Search::operator()(const Branches::Ptr  &branches_,
                                   const fs::path       &fusepath_,
                                   std::vector<Branch*> &paths_) const
{
  return Policies::Search::eppfrd(branches_,fusepath_,paths_);
}

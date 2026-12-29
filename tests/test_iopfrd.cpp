#include "policy_iopfrd_core.hpp"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <random>
#include <set>
#include <string>
#include <vector>

using IOPFRDCore::Candidate;

static auto
make_rng(const uint64_t seed)
{
  return [rng = std::mt19937_64(seed)](const uint64_t limit) mutable -> uint64_t {
    if(limit == 0)
      return 0;
    std::uniform_int_distribution<uint64_t> dist(0, limit - 1);
    return dist(rng);
  };
}

static void
test_all_idle_matches_pfrd()
{
  std::vector<uint64_t> avails = {48, 32, 31, 31, 16, 16, 16, 16, 15, 15};
  std::vector<Candidate> cands;
  uint64_t sum = 0;
  for(std::size_t i = 0; i < avails.size(); ++i)
    {
      cands.push_back({"/mnt/d" + std::to_string(i), avails[i], 0, i});
      sum += avails[i];
    }

  auto rng = make_rng(12345);
  std::vector<int> hits(avails.size(), 0);
  const int trials = 20000;
  for(int i = 0; i < trials; ++i)
    {
      std::size_t idx = 0;
      assert(IOPFRDCore::select(cands, rng, &idx));
      hits[idx]++;
    }

  for(std::size_t i = 0; i < avails.size(); ++i)
    {
      const double expected = static_cast<double>(avails[i]) / static_cast<double>(sum);
      const double actual   = static_cast<double>(hits[i]) / static_cast<double>(trials);
      assert(std::fabs(actual - expected) < 0.015);
    }
  std::cout << "[PASS] all_idle_matches_pfrd\n";
}

static void
test_10_concurrent_opens_0_collisions()
{
  std::vector<Candidate> cands;
  for(std::size_t i = 0; i < 10; ++i)
    cands.push_back({"/mnt/d" + std::to_string(i), (i == 0 ? 48ULL : 16ULL), 0, i});

  auto rng = make_rng(1);
  std::set<std::size_t> seen;
  for(int i = 0; i < 10; ++i)
    {
      std::size_t idx = 999;
      assert(IOPFRDCore::select(cands, rng, &idx));
      assert(seen.insert(idx).second);
      cands[idx].open_count++;
    }
  assert(seen.size() == 10);
  std::cout << "[PASS] 10_concurrent_opens_0_collisions\n";
}

static void
test_12_concurrent_opens_balanced()
{
  std::vector<Candidate> cands;
  for(std::size_t i = 0; i < 10; ++i)
    cands.push_back({"/mnt/d" + std::to_string(i), 20, 0, i});

  auto rng = make_rng(2);
  for(int i = 0; i < 12; ++i)
    {
      std::size_t idx = 999;
      assert(IOPFRDCore::select(cands, rng, &idx));
      cands[idx].open_count++;
    }

  int ones = 0, twos = 0;
  for(const auto &c : cands)
    {
      if(c.open_count == 1) ones++;
      else if(c.open_count == 2) twos++;
      else assert(false);
    }
  assert(ones == 8 && twos == 2);
  std::cout << "[PASS] 12_concurrent_opens_balanced\n";
}

static void
test_released_branch_immediately_preferred()
{
  // Branches 0..8 have open_count=1, branch 9 just closed (open_count=0, tiny space)
  std::vector<Candidate> cands;
  for(std::size_t i = 0; i < 9; ++i)
    cands.push_back({"/mnt/d" + std::to_string(i), 1000, 1, i});
  cands.push_back({"/mnt/d9", 1, 0, 9});

  auto rng = make_rng(3);
  std::size_t idx = 999;
  assert(IOPFRDCore::select(cands, rng, &idx));
  assert(idx == 9);
  std::cout << "[PASS] released_branch_immediately_preferred\n";
}

static void
test_pfrd_tiebreak_when_min_count_gt_0()
{
  // All branches have open_count=1 except branch 0 (open_count=2)
  // Ties at min_count=1: branch 1 (80) vs branch 2 (20) -> 80/20 split
  std::vector<Candidate> cands = {
    {"/mnt/d0", 1000, 2, 0},
    {"/mnt/d1", 80,   1, 1},
    {"/mnt/d2", 20,   1, 2},
  };
  auto rng = make_rng(4);
  int h1 = 0, h2 = 0;
  const int trials = 10000;
  for(int i = 0; i < trials; ++i)
    {
      std::size_t idx = 999;
      assert(IOPFRDCore::select(cands, rng, &idx));
      assert(idx != 0);
      if(idx == 1) h1++;
      else if(idx == 2) h2++;
    }
  assert(std::fabs(static_cast<double>(h1) / trials - 0.80) < 0.02);
  assert(std::fabs(static_cast<double>(h2) / trials - 0.20) < 0.02);
  std::cout << "[PASS] pfrd_tiebreak_when_min_count_gt_0\n";
}

static void
test_low_space_shrunk_pool()
{
  // Only 3 eligible branches left above minfreespace
  std::vector<Candidate> cands = {
    {"/mnt/d0", 80, 0, 0},
    {"/mnt/d1", 70, 0, 1},
    {"/mnt/d2", 60, 0, 2},
  };
  auto rng = make_rng(5);
  for(int i = 0; i < 12; ++i)
    {
      std::size_t idx = 999;
      assert(IOPFRDCore::select(cands, rng, &idx));
      cands[idx].open_count++;
    }
  assert(cands[0].open_count == 4);
  assert(cands[1].open_count == 4);
  assert(cands[2].open_count == 4);
  std::cout << "[PASS] low_space_shrunk_pool\n";
}

static void
test_single_and_empty_eligible()
{
  auto rng = make_rng(6);
  std::size_t idx = 999;
  std::vector<Candidate> empty;
  assert(!IOPFRDCore::select(empty, rng, &idx));

  std::vector<Candidate> one = {{"/mnt/d0", 50, 7, 0}};
  assert(IOPFRDCore::select(one, rng, &idx));
  assert(idx == 0);
  std::cout << "[PASS] single_and_empty_eligible\n";
}

static void
test_zero_spaceavail_uniform_fallback()
{
  std::vector<Candidate> cands = {
    {"/mnt/d0", 0, 0, 0},
    {"/mnt/d1", 0, 0, 1},
    {"/mnt/d2", 0, 0, 2},
  };
  auto rng = make_rng(7);
  std::set<std::size_t> seen;
  for(int i = 0; i < 3; ++i)
    {
      std::size_t idx = 999;
      assert(IOPFRDCore::select(cands, rng, &idx));
      assert(seen.insert(idx).second);
      cands[idx].open_count++;
    }
  std::cout << "[PASS] zero_spaceavail_uniform_fallback\n";
}

int
main()
{
  test_all_idle_matches_pfrd();
  test_10_concurrent_opens_0_collisions();
  test_12_concurrent_opens_balanced();
  test_released_branch_immediately_preferred();
  test_pfrd_tiebreak_when_min_count_gt_0();
  test_low_space_shrunk_pool();
  test_single_and_empty_eligible();
  test_zero_spaceavail_uniform_fallback();
  std::cout << "ALL 8 UNIT TESTS PASSED\n";
  return 0;
}

/* Pre-indexed, immutable view of the skill catalog. Cheaply copyable (shared
 * backing data) and pointer-stable. Every job-partitioned bucket preserves the
 * std::map key order of all() so floating-point totals match a full scan.
 */
#ifndef MS_SRC_SKILL_CATALOG_H_
#define MS_SRC_SKILL_CATALOG_H_

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "src/protos/character.pb.h"
#include "src/protos/skill.pb.h"

namespace ms {

using BoostHeirs = std::map<std::string, std::vector<std::string>>;

class SkillCatalog {
 public:
  // `raw` points into all() (needed for HoldsSkillFrom / LineSkillLevel);
  // `for_job` has line_overrides merged for that job (equals `raw` when none
  // applies).
  struct JobSkill {
    const Skill* raw = nullptr;
    const Skill* for_job = nullptr;
  };

  // Empty catalog (zero heap allocation).
  explicit SkillCatalog();

  static SkillCatalog Build(std::map<std::string, Skill> skills);

  const std::map<std::string, Skill>& all() const;
  const BoostHeirs& boost_heirs() const;

  // First skill in catalog key order with display name `name`, or nullptr.
  const Skill* FindByName(std::string_view name) const;

  // Skills potentially held by `job` (own books, beginner, common V, link,
  // equip-granted, line-held, and empowered/magazine skills) in exact key
  // order.
  const std::vector<JobSkill>& for_job(Job job) const;
  // Subset of for_job(job) with account_levels_per_level() > 0.
  const std::vector<JobSkill>& account_for_job(Job job) const;
  const std::vector<const Skill*>& supersedes_for_job(Job job) const;
  // All skills with !replaces_skill_name().empty() (checked regardless of job).
  const std::vector<const Skill*>& replaces_skills() const;
  const std::vector<const Skill*>& buffs_for_job(Job job) const;
  const std::vector<const Skill*>& boost_for_job(Job job) const;
  const std::vector<const Skill*>& ally_grants_for_job(Job job) const;
  const std::vector<const Skill*>& bonus_level_skills() const;
  const std::vector<const Skill*>& ally_bonus_level_skills() const;
  const std::vector<const Skill*>& arcane_force_skills() const;
  // Skills placed in `job`'s own books (or beginner) with base.mastery > 0.
  const std::vector<const Skill*>& mastery_for_job(Job job) const;

 private:
  struct Data;
  explicit SkillCatalog(std::shared_ptr<const Data> data);

  std::shared_ptr<const Data> data_;
};

}  // namespace ms

#endif  // MS_SRC_SKILL_CATALOG_H_

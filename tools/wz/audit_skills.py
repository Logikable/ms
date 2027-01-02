"""Audits every shipped skill against the GMS client's own tooltip text.

The client's `h` line names each number its tooltip states -- `#mobCount`,
`#attackCount`, `#cooltime` and the rest. That says which levers GMS gives a
skill, so a skill we model with no cooldown whose tooltip states one, or one we
give a hit count GMS never mentions, is a modelling error this catches.

  python3 tools/wz/audit_skills.py [--verbose]

It reads tools/wz/string_cache.json.gz, which build_cache.py writes. It checks
which levers a skill has, not their values; audit_values.py compares the
per-level numbers.
"""
import argparse
import collections
import glob
import gzip
import json
import os
import re

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
CACHE = os.path.join(HERE, 'string_cache.json.gz')

# Skill kinds a LEVERS row applies to. ANY applies to every kind.
ATTACK = {'SKILL_KIND_ATTACK'}
TIMED = {'SKILL_KIND_ACTIVE'}
ANY = None

# A GMS tooltip placeholder, the proto fields that model what it states, and
# the skill kinds the comparison applies to.
#
# Only placeholders naming one lever unambiguously are listed: `#x`, `#y` and
# the flat ATT/MATT pair mean whatever a given skill needs.
#
# The kinds matter because this engine turns a buff a player would keep up
# forever into a passive with no timer. So GMS stating `#time` or `#cooltime`
# on one is the design working, not a gap. Only skills modelled with their own
# timer are worth comparing.
LEVERS = [
    ('mobCount', ['max_enemies'], ATTACK),
    ('attackCount', ['lines'], ATTACK),
    ('damage', ['skill_pct'], ATTACK),
    ('cooltime', ['cooldown_seconds'], TIMED),
    ('time', ['duration_seconds', 'duration_seconds_per_level'], TIMED),
    ('ignoreMobpdpR', ['ied_pct'], ANY),
    ('cr', ['crit_rate'], ANY),
    ('damR', ['damage_pct', 'final_dmg_pct_per_combo_orb'], ANY),
    ('bdR', ['boss_pct'], ANY),
    ('pdR', ['final_dmg_pct'], ANY),
    ('criticaldamage', ['crit_dmg'], ANY),
]

# GMS writes many levers as a bare `#x`/`#y` rather than by name; Sharp Eyes
# states its critical rate as `#x`. A tooltip with one of these could mean any
# lever, so it's no evidence that a lever we model is missing.
VAGUE = {'x', 'y', 'z', 'u', 'v', 'w', 'q', 's', 'c'}

# A GMS skill id is <branch><job><n>: 3120005 is the archer branch, the Bow
# Master's job, its fifth skill. Other classes reuse these names (the Wind
# Archer's Bow Mastery is 13100025 and grants Final Damage the Hunter's 3100000
# doesn't), so matching on name alone would silently compare against another
# class's skill. This scopes the audit to Explorers.
JOB_PREFIX = {
    'JOB_ADVANCEMENT_COMMON': '000',
    'JOB_ADVANCEMENT_SWORDMAN': '100',
    'JOB_ADVANCEMENT_DEMON_SLAYER': '3100',
    'JOB_ADVANCEMENT_DEMON_SLAYER_II': '3110',
    'JOB_ADVANCEMENT_DEMON_SLAYER_III': '3111',
    'JOB_ADVANCEMENT_DEMON_SLAYER_IV': '3112',
    'JOB_ADVANCEMENT_FIGHTER': '110',
    'JOB_ADVANCEMENT_CRUSADER': '111',
    'JOB_ADVANCEMENT_HERO': '112',
    'JOB_ADVANCEMENT_PAGE': '120',
    'JOB_ADVANCEMENT_WHITE_KNIGHT': '121',
    'JOB_ADVANCEMENT_PALADIN': '122',
    'JOB_ADVANCEMENT_SPEARMAN': '130',
    'JOB_ADVANCEMENT_BERSERKER': '131',
    'JOB_ADVANCEMENT_DARK_KNIGHT': '132',
    'JOB_ADVANCEMENT_MAGICIAN': '200',
    'JOB_ADVANCEMENT_FIRE_POISON_WIZARD': '210',
    'JOB_ADVANCEMENT_FIRE_POISON_MAGE': '211',
    'JOB_ADVANCEMENT_FIRE_POISON_ARCH_MAGE': '212',
    'JOB_ADVANCEMENT_ICE_LIGHTNING_WIZARD': '220',
    'JOB_ADVANCEMENT_ICE_LIGHTNING_MAGE': '221',
    'JOB_ADVANCEMENT_ICE_LIGHTNING_ARCH_MAGE': '222',
    'JOB_ADVANCEMENT_CLERIC': '230',
    'JOB_ADVANCEMENT_PRIEST': '231',
    'JOB_ADVANCEMENT_BISHOP': '232',
    'JOB_ADVANCEMENT_ARCHER': '300',
    'JOB_ADVANCEMENT_HUNTER': '310',
    'JOB_ADVANCEMENT_RANGER': '311',
    'JOB_ADVANCEMENT_BOW_MASTER': '312',
    'JOB_ADVANCEMENT_CROSSBOWMAN': '320',
    'JOB_ADVANCEMENT_SNIPER': '321',
    'JOB_ADVANCEMENT_MARKSMAN': '322',
    'JOB_ADVANCEMENT_ROGUE': '400',
    'JOB_ADVANCEMENT_ASSASSIN': '410',
    'JOB_ADVANCEMENT_HERMIT': '411',
    'JOB_ADVANCEMENT_NIGHT_LORD': '412',
    'JOB_ADVANCEMENT_BANDIT': '420',
    'JOB_ADVANCEMENT_CHIEF_BANDIT': '421',
    'JOB_ADVANCEMENT_SHADOWER': '422',
}

# Fifth-job skills have their own id space: 400 then a two-digit branch, so
# Weapon Aura is 400011000 and Guided Arrow 400031000. A V node names no
# job_advancement (it belongs to a whole line, or to everyone), so the folder
# its file is in says which pool to search.
V_PREFIX = {'common': '40000', 'shared': '40000', 'warrior': '40001',
            'magician': '40002', 'bowman': '40003', 'thief': '40004',
            'demon': '40001'}

# Skills whose GMS name this repo deliberately doesn't use. Each is a design
# decision recorded where it was made, not a name to fix.
KNOWN_RENAMES = {
    'Advanced Combo Attack - Barricade': 'GMS calls it Barricade Mastery',
    'Dark Metamorphosis - Bulwark': 'GMS\'s Enhance ignores reflection, which is dead here',
    'Demon Lash - Fury': 'GMS\'s name ends in a space',
    'Elemental Adaptation': 'GMS qualifies it "(Fire, Poison)" / "(Ice, Lightning)"',
    'Final Attack: Bow': 'GMS names bow and crossbow alike "Final Attack"',
    'Final Attack: Crossbow': 'GMS names bow and crossbow alike "Final Attack"',
    'Final Pact - Reduce Cooldown': 'our own hyper for a skill GMS gave none',
    'Frailty Curse - Bulwark': 'our own hyper for a skill GMS gave none',
    'Ice Strike - Extra Strike': 'GMS moved the I/L hypers off Ice Strike',
    'Ice Strike - Reinforce': 'GMS moved the I/L hypers off Ice Strike',
    'Ice Strike - Spread': 'GMS moved the I/L hypers off Ice Strike',
    'Sharp Eyes - Bulwark': 'our own hyper for a skill GMS gave none',
}


def our_skills():
    """Every shipped skill: path -> (name, text, the id prefixes it may take).

    Keyed by path, not name: three books each have their own Final Attack and
    Weapon Mastery, and keying by name would keep one and drop the rest.
    """
    out = {}
    pattern = os.path.join(ROOT, 'data', 'skills', '**', '*.textproto')
    for path in glob.glob(pattern, recursive=True):
        text = open(path).read()
        m = re.search(r'^name:\s*"([^"]*)"', text, re.M)
        if not m:
            continue
        rel = os.path.relpath(path, ROOT)
        # A V node pool and a job's book both have a skill called Quad Star,
        # and the 5th job's id sorts first. So a skill searches only the one
        # id space it belongs to, never both.
        # HEXA common nodes sit in 50000 the way V common nodes sit in 40000.
        # So do the skills that level with one, like Sol Hecate's Styx.
        sixth = os.path.join('data', 'skills', 'shared', 'sixth')
        if (re.search(r'^hexa_node:\s*HEXA_NODE_KIND_COMMON', text, re.M) or
                rel.startswith(sixth)):
            prefixes = {'50000'}
        elif re.search(r'^v_node:', text, re.M):
            # The node's own line, plus the shared pool: GMS files the nodes
            # every warrior shares under 40000, not under each branch.
            branch = rel.split(os.sep)[2] if rel.count(os.sep) > 2 else ''
            prefixes = {V_PREFIX['common']}
            if branch in V_PREFIX:
                prefixes.add(V_PREFIX[branch])
        else:
            jobs = set(re.findall(r'job_advancement:\s*(\S+)', text))
            prefixes = {JOB_PREFIX[j] for j in jobs if j in JOB_PREFIX}
        out[rel] = (m.group(1), text, prefixes)
    return out


def gms_skills(cache):
    """Named GMS skills: name -> [(id, entry)], our classes' ids only.

    Every id is kept, not just the richest. The caller decides which one a
    shipped skill means, from the job its placement names.
    """
    out = collections.defaultdict(list)
    for sid, entry in cache['Skill.img'].items():
        if not isinstance(entry, dict) or not isinstance(entry.get('name'), str):
            continue
        if not sid.isdigit() or len(sid) not in (7, 8, 9):
            continue
        if len(sid) == 8 and sid[:4] not in JOB_PREFIX.values():
            continue                          # a class we don't have
        if len(sid) == 9 and not sid.startswith(('400', '500')):
            continue                          # 9 digits not 5th or 6th job
        out[entry['name']].append((sid, entry))
    return out


def candidates(entries, prefixes):
    """Every entry whose id is in one of this skill's jobs. GMS reuses a name
    for a job's attack and its passive half (Blizzard is both an attack and a
    Final Attack, both 222x), so the caller picks between these."""
    if not prefixes:
        return []
    out = []
    for sid, entry in sorted(entries):
        key = {9: sid[:5], 8: sid[:4]}.get(len(sid), sid.zfill(7)[:3])
        if key in prefixes:
            out.append((sid, entry))
    return out


def pick(entries, prefixes):
    """The entry whose id is in one of this skill's jobs, if any."""
    found = candidates(entries, prefixes)
    return found[0] if found else None


def placeholders(entry):
    """The `#field` names a skill's tooltip states.

    Only `h`. A skill's `ph` is the pre-revamp readout GMS still ships, and
    reading both would credit a skill with levers the live version dropped.
    """
    return set(re.findall(r'#([a-zA-Z][a-zA-Z0-9]*)', str(entry.get('h', ''))))


def load_cache():
    with gzip.open(CACHE, 'rt') as f:
        return json.load(f)


def skill_kind(text):
    m = re.search(r'^kind:\s*(\S+)', text, re.M)
    return m.group(1) if m else ''


def has_field(text, field):
    """Whether a field is set anywhere; `base { skill_pct: 1.2 }` counts."""
    return re.search(r'(?:^|[{\s])%s:' % re.escape(field), text, re.M) is not None


def audit():
    cache = load_cache()
    ours, theirs = our_skills(), gms_skills(cache)
    findings = collections.defaultdict(list)
    matched = 0
    for path in sorted(ours):
        name, text, prefixes = ours[path]
        found = pick(theirs.get(name, []), prefixes)
        if found is None:
            if name not in KNOWN_RENAMES:
                note = 'no Explorer id in %s' % (','.join(sorted(prefixes)) or '?')
                findings['unmatched'].append((name, path, note))
            continue
        matched += 1
        sid, entry = found
        states = placeholders(entry)
        kind = skill_kind(text)
        for tag, fields, kinds in LEVERS:
            if kinds is not None and kind not in kinds:
                continue
            models = any(has_field(text, f) for f in fields)
            if tag in states and not models:
                findings['missing'].append((name, path, '%s (GMS #%s)' % (fields[0], tag)))
            elif models and tag not in states and not (states & VAGUE):
                findings['extra'].append((name, path, '%s (no GMS #%s)' % (fields[0], tag)))
    return matched, len(ours), findings


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--verbose', action='store_true')
    args = ap.parse_args()
    matched, total, findings = audit()
    print('matched %d/%d shipped skills against GMS %s\n' % (
        matched, total, load_cache()['_version']))
    titles = {
        'unmatched': 'Named nothing in the client (and not a recorded rename)',
        'missing': 'GMS states a number this skill does not model',
        'extra': 'This skill models a number GMS never states',
    }
    for key in ('unmatched', 'missing', 'extra'):
        rows = findings[key]
        print('%s: %d' % (titles[key], len(rows)))
        for name, path, note in rows if args.verbose else rows[:25]:
            print('  %-34s %-22s %s' % (name[:34], note, path))
        if not args.verbose and len(rows) > 25:
            print('  ... %d more (--verbose)' % (len(rows) - 25))
        print()


if __name__ == '__main__':
    main()

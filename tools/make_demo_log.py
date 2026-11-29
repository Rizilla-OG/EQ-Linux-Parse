# make_demo_log.py -- writes a made-up EverQuest log for docs and screenshots.
#
# Every name is invented, so screenshots taken from it show no real players.
# A raid of 18 fights a few trash mobs and a boss, "Overlord Vexxa", who
# casts on a steady timer; clerics heal, a bard sings, a beastlord's warder
# and a mage pet fight, someone dies, buffs land and fade on the logging
# character, Tester. A named, "Captain Morvane", is killed twice ten minutes
# apart (Tester dies on the second), exp and AA lines follow kills, and the
# night ends with chat, loot and rolls. Same seed, same log, every run.
#
# python3 tools/make_demo_log.py docs/demo/Logs/eqlog_Tester_demoserver.txt

import random
import sys
import time

random.seed(7)
out_path = sys.argv[1]

# name, class, what they do
raid = [
    ("Tester", "MNK", "melee"),     ("Brakka", "WAR", "melee"),   ("Selveth", "WIZ", "nuke"),
    ("Orrin", "WIZ", "nuke"),       ("Kaelith", "MAG", "nuke"),   ("Mordrel", "NEC", "dot"),
    ("Thessa", "SHM", "dot"),       ("Vael", "RNG", "bow"),       ("Quill", "ROG", "melee"),
    ("Hollis", "CLR", "heal"),      ("Brindle", "CLR", "heal"),   ("Faewen", "DRU", "heal"),
    ("Lyrra", "BRD", "song"),       ("Garruk", "BST", "melee"),   ("Ishar", "ENC", "nuke"),
    ("Durnok", "PAL", "melee"),     ("Velka", "SHD", "melee"),    ("Rhosk", "BER", "melee"),
]
spells = {
    "nuke": ["Ancient: Burning Star", "Glacial Lance", "Arc of Storms"],
    "dot":  ["Wither of Ages", "Venom of the Deep"],
    "heal": ["Radiant Mending", "Grace of the Grove"],
    "song": ["Chant of the Warhost", "Hymn of Swift Feet"],
}
verbs = { "melee": ["slashes", "crushes", "pierces", "punches", "kicks", "hits"], "bow": ["shoots"] }

t = time.mktime((2026, 11, 28, 20, 0, 0, 0, 0, -1))
lines = []

def say (text, step = 0.0):
    global t
    t += step
    stamp = time.strftime("%a %b %d %H:%M:%S %Y", time.localtime(t))
    lines.append(f"[{stamp}] {text}")

kills = 0

def fight (mob, seconds, boss = False, tester_dies = False):
    global t
    start = t
    while t - start < seconds:
        for name, cls, role in raid:
            r = random.random()
            if role in ("melee", "bow"):
                verb = random.choice(verbs[role])
                if r < 0.15:
                    if name == "Tester":
                        say(f"You try to punch {mob}, but miss!")
                    else:
                        say(f"{name} tries to hit {mob}, but misses!")
                    continue
                amount = random.randint(80, 420) * (2 if boss else 1)
                tag = " (Critical)" if r > 0.92 else ""
                if name == "Tester":
                    say(f"You punch {mob} for {amount} points of damage.{tag}")
                else:
                    say(f"{name} {verb} {mob} for {amount} points of damage.{tag}")
            elif role == "nuke" and r < 0.35:
                spell = random.choice(spells["nuke"])
                say(f"{name} hit {mob} for {random.randint(900, 3400)} points of fire damage by {spell}.")
            elif role == "dot" and r < 0.4:
                spell = random.choice(spells["dot"])
                say(f"{mob} has taken {random.randint(300, 900)} damage from {spell} by {name}.")
            elif role == "heal" and r < 0.3:
                target = random.choice(["Brakka", "Brakka", "Durnok", "Tester"])
                full = random.randint(1500, 4000)
                landed = full if random.random() < 0.6 else random.randint(200, full)
                say(f"{name} healed {target} for {landed} ({full}) hit points by {random.choice(spells['heal'])}.")
            elif role == "song" and r < 0.2:
                say(f"{name} begins singing {random.choice(spells['song'])}.")
        # pets, damage shield, the mob hitting back
        say(f"Garruk`s warder bites {mob} for {random.randint(60, 200)} points of damage.")
        say(f"Zabekn bites {mob} for {random.randint(60, 200)} points of damage.")
        say(f"{mob} is pierced by Durnok's thorns for {random.randint(10, 40)} points of non-melee damage.")
        tank = "Brakka" if random.random() < 0.8 else "Durnok"
        for _ in range(3 if boss else 1):
            if random.random() < 0.35:
                say(f"{mob} tries to hit {tank}, but {tank} {random.choice(['parries', 'dodges', 'ripostes'])}!")
            else:
                say(f"{mob} hits {tank} for {random.randint(400, 1600) if boss else random.randint(100, 400)} points of damage.")
        if boss and int(t - start) % 30 == 0:
            say(f"{mob} begins casting Shadow Tempest.")
            for name, _, _ in raid[:8]:
                victim = "you" if name == "Tester" else name
                say(f"{mob} hit {victim} for 350 points of magic damage by Shadow Tempest.")
        t += 1.0
    if boss:
        say("Quill has died.")
    if tester_dies:
        for amount in (1210, 980, 1460, 1720):
            say(f"{mob} hits YOU for {amount} points of damage.")
        say(f"Hollis healed you for 1650 (1650) hit points by Radiant Mending.")
        say(f"{mob} hits YOU for 2210 points of damage.")
        say(f"You have been slain by {mob}!")
    say(f"{mob} has been slain by Brakka!")
    # experience, now and then with how much, and an AA point every few kills
    global kills
    kills += 1
    say("You gained raid experience (with a bonus)!" + (f" ({random.uniform(0.05, 0.4):.3f}%)" if kills % 2 else ""), 1)
    if kills % 2 == 0:
        say(f"You have gained an ability point!  You now have {kills // 2} ability point{'s' if kills > 2 else ''}.")

say("Logging to 'eqlog.txt' is now *ON*.")
say("Zabekn says, 'My leader is Kaelith.'")
say("[60 Grandmaster (Monk)] Tester (Iksar) <Demo Guild>")
say("You have entered Duskhollow Keep.", 1)
say("You feel the spirit of wolf enter you.", 1)
say("Hollis tells the raid, 'buffs going up, pull in 2'", 3)
for mob in ["a shadow acolyte", "a shadow acolyte", "a bone sentry"]:
    fight(mob, random.randint(25, 45))
    t += random.randint(20, 40)
# a named camped twice, ten minutes apart (the spawn timer learns 10:00)
say("You activate Thunderkick Discipline.")
fight("Captain Morvane", 40)
first_kill = t
t = first_kill + 600 - 41
say("Brakka tells the raid, 'Morvane is back up'")
fight("Captain Morvane", 40, tester_dies = True)
say("Hollis tells you, 'rezzing you'", 20)
say("You regain some experience from resurrection. (96%)", 15)
t += 30
say("Selveth tells the raid, 'boss next, watch Shadow Tempest'")
fight("Overlord Vexxa", 180, boss = True)
say("Hollis tells you, 'nice job'", 5)
say("Brakka tells the raid, 'loot is up, roll 0-100 for the Shadowed Blade'", 3)
say("Kaelith tells the group, 'mana check?'", 2)
say("Thessa tells the guild, 'Vexxa down! grats all'", 1)
say("Vael says out of character, 'anyone selling Bone Chips?'", 2)
say("--Brakka has looted a Shadowed Blade from Overlord Vexxa's corpse.--", 2)
say("--You have looted 2 Spell: Shadow Ward from Overlord Vexxa's corpse.--", 1)
say("--Selveth has looted a Glowing Orb of Night from Overlord Vexxa's corpse.--", 1)
for name, roll in (("Orrin", 42), ("Velka", 88), ("Tester", 67), ("Quill", 91), ("Durnok", 12)):
    say(f"**A Magic Die is rolled by {name}.", 2)
    say(f"**It could have been any number from 0 to 100, but this time it turned up a {roll}.")
say("Brakka tells the raid, 'Quill wins with 91'", 3)
say("The spirit of wolf leaves you.", 2)

import os
os.makedirs(os.path.dirname(out_path), exist_ok = True)
with open(out_path, "w") as f:
    f.write("\n".join(lines) + "\n")
print(f"{len(lines)} lines -> {out_path}")

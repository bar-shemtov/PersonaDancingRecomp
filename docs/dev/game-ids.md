# Game IDs and tables

The numbers P3D and P5D use for songs, dancers, modifiers, add-ons and items, and where their tables are.
Read from both executables (P3D CUSA12636 and P5D CUSA12380) on 2026-12-26. Guest addresses are
hexadecimal and image-relative. The song and modifier tables are byte for byte the same in both games; the
item tables differ only where noted.

Related: [combining the games](combined-games.md), [commands to start a song](testing.md#controlling-the-game),
[function guide](p3d-functions.md).

- [Numbering](#numbering) · [Dancers](#dancers) · [Songs](#songs) · [Difficulties and modes](#difficulties-and-modes)
- [Modifiers](#modifiers) · [Add-ons](#add-ons) · [Items](#items) · [Screens and buttons](#screens-and-buttons)
- [Addresses in both games](#addresses-in-both-games) · [Environment variables](#environment-variables)

## Numbering

Songs and dancers are `100 × title + n`: 1xx is Persona 3, 2xx Persona 5. Song group 3 (301–311) has records without
names; their use is not known. Names of Persona 4 characters are in the executables too, but the dancer
tables have room for titles 1 and 2 only.

The code also uses a **slot** (0–32) for a dancer: 0 is nobody, 1–16 are 101–116, 17 is unused (200) and
18–32 are 201–215. `c8720` turns an ID into its slot and `c8790` does the reverse. Bit masks over dancers of both titles
use slots; masks inside an item use `n` with the item's own title.

## Dancers

| ID | Slot | Persona 3 | ID | Slot | Persona 5 |
| --- | --- | --- | --- | --- | --- |
| 101 | 1 | Makoto Yuki | 201 | 17 | Ren Amamiya (Joker) |
| 102 | 2 | Yukari Takeba | 202 | 18 | Ryuji Sakamoto |
| 103 | 3 | Junpei Iori | 203 | 19 | Morgana |
| 104 | 4 | Akihiko Sanada | 204 | 20 | Ann Takamaki |
| 105 | 5 | Mitsuru Kirijo | 205 | 21 | Yusuke Kitagawa |
| 106 | 6 | Fuuka Yamagishi | 206 | 22 | Makoto Niijima |
| 107 | 7 | Aigis | 207 | 23 | Haru Okumura |
| 108 | 8 | Ken Amada | 208 | 24 | Futaba Sakura |
| 109 | 9 | Koromaru | 209 | 25 | Goro Akechi |
| 110 | 10 | Shinjiro Aragaki | 210 | 26 | Justine |
| 111 | 11 | Elizabeth | 211 | 27 | Caroline |
| 112 | 12 | Theodore | 212 | 28 | Lavenza |
| 113 | 13 | Labrys | 213 | 29 | – |
| 114 | 14 | Hatsune Miku | 214 | 30 | – |
| 115 | 15 | Sho Minazuki | 215 | 31 | – |
| 116 | 16 | Margaret | 216 | 32 | – |

The table `44d760` lists the 24 selectable ones: 101–108, 110–112, 116 and 201–212. Labrys (113) and Sho (115) dance
only in their add-on songs. No song or list uses Koromaru (109) or Hatsune Miku (114) as a dancer. Justine and
Caroline (210, 211) dance as a pair: songs and partners name 210.

## Songs

Column notes:

- **Partners**: the dancers the song offers as partners. "All dance" marks the finales, where they are on stage together.
  A song without a dancer plays a movie and has no costumes, partners or Choreography Mode.
- **Levels**: the number shown for easy, normal, hard and All Night.
- **Add-on**: the [add-on](#add-ons) that brings the song; – is on the disc of its game.

### Persona 3 (1xx)

| ID | Song | Dancer | Partners | BPM | Length | Levels E/N/H/A | Add-on |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 101 | Brand New Days (Yuyoyuppe Remix) | 101 Makoto | 102, 103, 106, 107 | 145 | 3:00 | 2/6/11/16 | – |
| 102 | Mass Destruction ("P3" + "P3F" ver.) | 101 Makoto | 104, 105, 108, 111 | 119 | 2:59 | 2/7/13/17 | – |
| 103 | When the Moon Reaches for the Stars (Hideki Naganuma Remix) | 102 Yukari | 101, 103, 105, 107 | 180 | 2:55 | 5/7/13/19 | – |
| 104 | Want to Be Close (ATOLS Remix) | 102 Yukari | 104, 106, 108, 111 | 130 | 2:52 | 2/6/11/18 | – |
| 105 | Deep Mentality (Lotus Juice Remix) | 103 Junpei | 101, 102, 105, 108 | 124 | 3:13 | 2/7/11/16 | – |
| 106 | Deep Breath Deep Breath (Yuu Miyake Remix) | 103 Junpei | 104, 106, 107, 111 | 135 | 2:46 | 4/8/14/19 | – |
| 107 | Soul Phrase | 104 Akihiko | 101, 102, 103, 105 | 176 | 2:55 | 3/7/12/18 | – |
| 108 | Light the Fire Up in the Night DARK HOUR + MIDNIGHT | 104 Akihiko | 106, 107, 108, 111 | 170 | 2:42 | 4/8/15/20 | – |
| 109 | Burn My Dread (Novoiski Remix) | 105 Mitsuru | 101, 102, 107, 108 | 110 | 2:50 | 3/9/14/18 | – |
| 110 | When the Moon Reaches for the Stars | 105 Mitsuru | 103, 104, 106, 111 | 180 | 3:27 | 3/8/11/17 | – |
| 111 | Time (ATLUS Kitajoh Remix) | 106 Fuuka | 101, 102, 103, 107 | 158 | 3:06 | 3/6/12/17 | – |
| 112 | Wiping All Out (ATLUS Kozuka Remix) | 106 Fuuka | 104, 105, 108, 111 | 123 | 3:35 | 3/10/14/20 | – |
| 113 | A Way of Life (ATLUS Kitajoh Remix) | 107 Aigis | 101, 102, 103, 108 | 120 | 3:16 | 1/5/10/16 | – |
| 114 | Heartful Cry (ATLUS Konishi Remix) | 107 Aigis | 104, 105, 106, 111 | 210 | 3:41 | 4/9/14/19 | – |
| 115 | Light the Fire Up in the Night DARK HOUR + MIDNIGHT (sasakure.UK Remix) | 108 Ken | 101, 104, 105, 111 | 170 | 3:01 | 3/5/12/18 | – |
| 116 | Mass Destruction (Tetsuya Kobayashi Remix) | 108 Ken | 102, 103, 106, 107 | 238 | 3:31 | 5/9/16/20 | – |
| 117 | Aria of the Soul (T.Komine Remix) | 111 Elizabeth | 101, 107, 113, 116 | 136 | 3:11 | 5/7/13/19 | – |
| 118 | Burn My Dread | 101 Makoto | 102, 103, 104, 105, 106, 107, 108 (all dance) | 97.5–195 | 4:43 | 5/9/13/21 | – |
| 119 | Battle Hymn of the Soul (Daisuke Asakura Remix) | – | – | 175 | 3:10 | 3/6/14/18 | – |
| 120 | Memories of You (ATLUS Meguro Remix) | – | – | 125 | 3:20 | 2/7/12/15 | – |
| 121 | Our Moment (OP ver.) | – | – | 126 | 1:39 | 4/7/13/18 | – |
| 122 | Moonlight Serendipity | – | – | 122 | 3:51 | 3/7/12/18 | – |
| 123 | Laser Beam (P-SOUND BOMB 2017) | – | – | 150 | 3:19 | 3/7/13/19 | – |
| 124 | Burn My Dread -Last Battle- | – | – | 118 | 2:56 | 2/5/11/17 | – |
| 125 | Brand New Days | – | – | 133 | 5:51 | 2/6/9/17 | – |
| 126 | Let's Go! Phoenix Ranger Featherman | – | – | 165 | 1:40 | 5/7/14/20 | 23 |
| 127 | Tanaka's Amazing Commodities (ATLUS Kozuka Remix) | – | – | 168 | 2:28 | 5/12/17/24 | 24 |
| 128 | A Way of Life -Deep inside my mind Remix- | 112 Theodore | 111, 113, 116, 210 | 105 | 2:48 | 2/6/13/19 | 25 |
| 129 | Today | 113 Labrys | 105, 107, 111, 112 | 170 | 3:15 | 5/8/15/22 | 26 |
| 130 | Break Out Of... (ATLUS Kitajoh Remix) | 115 Sho | 101, 105, 107, 113 | 175 | 3:00 | 5/8/15/23 | 27 |
| 131 | Battle Hymn of the Soul | 110 Shinjiro | 101, 104, 105, 108 | 150 | 3:15 | 4/7/16/22 | 28 |
| 132 | Voice (ATLUS Tsuchiya Remix) | – | – | 101 | 3:04 | 3/10/15/21 | 29 |
| 133 | Memories of You | – | – | 112 | 5:58 | 5/8/14/20 | 30 |
| 134 | More Than One Heart | – | – | 116 | 3:16 | 4/10/14/19 | 31 |
| 135 | Fate Is in Our Hands | – | – | 115 | 3:14 | 3/7/13/20 | 32 |
| 136 | Burn My Dread (OP ver.) | – | – | 97.5 | 1:34 | 4/8/14/21 | 33 |
| 137 | P3 FES (OP ver.) | – | – | 112 | 1:32 | 5/7/14/20 | 34 |
| 138 | Soul Phrase (OP ver.) | – | – | 176 | 1:34 | 3/6/12/18 | 35 |
| 139 | Battle Hymn of the Soul (P-SOUND BOMB 2017) | – | – | 150 | 2:57 | 5/8/14/20 | 36 |
| 140 | Heartful Cry (Game Symphony Japan) | – | – | 120 | 2:16 | 4/6/12/20 | 37 |
| 141 | Dance! (OP ver.) | – | – | 134.5 | 1:34 | 4/7/13/19 | 38 |
| 142 | Our Moment | – | – | 126 | 3:35 | 5/8/14/22 | 39 |
| 143 | Mass Destruction (Persona Music Fes 2013) | – | – | 119 | 3:53 | 4/9/14/20 | 40 |

The finale with the full cast is 118. 124 has "Last Battle" in its name but is a movie.

### Persona 5 (2xx)

| ID | Song | Dancer | Partners | BPM | Length | Levels E/N/H/A | Add-on |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 201 | Rivers in the Desert | 201 Joker | 203, 205, 206, 208 | 130 | 3:30 | 2/6/13/18 | – |
| 202 | Wake Up, Get Up, Get Out There (Jazztronik Remix) | 201 Joker | 202, 204, 207, 210 | 127 | 3:15 | 1/7/14/19 | – |
| 203 | Keeper of Lust | 202 Ryuji | 201, 204, 205, 206 | 112 | 3:26 | 3/8/13/17 | – |
| 204 | Blooming Villain (ATLUS Konishi Remix) | 202 Ryuji | 203, 207, 208, 210 | 118 | 3:31 | 1/8/14/18 | – |
| 205 | Hoshi to Bokura to (tofubeats Remix) | 203 Morgana | 201, 202, 204, 208 | 100 | 3:45 | 1/5/12/15 | – |
| 206 | Tokyo Daylight (ATLUS Kozuka Remix) | 203 Morgana | 205, 206, 207, 210 | 121 | 3:38 | 3/5/11/15 | – |
| 207 | Wake Up, Get Up, Get Out There | 204 Ann | 203, 205, 208, 210 | 127 | 3:40 | 4/6/13/16 | – |
| 208 | Rivers in the Desert (mito Remix) | 204 Ann | 201, 202, 206, 207 | 130 | 2:33 | 5/6/11/16 | – |
| 209 | Blooming Villain | 205 Yusuke | 201, 203, 206, 210 | 150 | 3:16 | 3/6/15/18 | – |
| 210 | Life Goes On | 205 Yusuke | 202, 204, 207, 208 | 110 | 2:48 | 2/5/10/14 | – |
| 211 | Price | 206 Makoto N. | 202, 203, 208, 210 | 184 | 2:50 | 4/7/14/18 | – |
| 212 | The Whims of Fate (Yukihiro Fukutomi Remix) | 206 Makoto N. | 201, 204, 205, 207 | 122 | 3:17 | 2/7/12/17 | – |
| 213 | Beneath the Mask (KAIEN Remix) | 207 Haru | 203, 206, 208, 210 | 150 | 3:18 | 4/5/10/17 | – |
| 214 | Will Power (Shacho Remix) | 207 Haru | 201, 202, 204, 205 | 144 | 3:10 | 1/6/11/16 | – |
| 215 | Last Surprise (Taku Takahashi Remix) | 208 Futaba | 201, 202, 204, 207 | 134 | 3:28 | 2/6/12/17 | – |
| 216 | When Mother Was There (ATLUS Kitajoh Remix) | 208 Futaba | 203, 205, 206, 210 | 124 | 3:11 | 2/8/11/16 | – |
| 217 | Life Will Change (ATLUS Meguro Remix) | 210 Justine, with 211 Caroline | 111, 112, 201, 203 | 135 | 2:55 | 4/8/14/18 | – |
| 218 | Yaldabaoth ~ Our Beginning | 201 Joker | 202, 203, 204, 205, 206, 207, 208 (all dance) | 190 | 5:21 | 5/10/15/20 | – |
| 219 | Last Surprise | – | – | 123 | 3:44 | 2/9/15/17 | – |
| 220 | Life Will Change | – | – | 132 | 3:55 | 2/8/13/18 | – |
| 221 | Groovy (OP ver.) | – | – | 178 | 1:42 | 4/8/14/19 | – |
| 222 | One Nightbreak | – | – | 110 | 4:00 | 3/9/15/21 | – |
| 223 | Rivers in the Desert (P-SOUND BOMB 2017) | – | – | 130 | 5:20 | 4/8/13/16 | – |
| 224 | Hoshi to Bokura to | – | – | 84 | 7:09 | 3/7/15/20 | – |
| 225 | Last Surprise (Jazztronik Remix) | – | – | 123 | 3:29 | 2/5/12/16 | – |
| 226 | Dream of Butterfly (OP ver.) | – | – | 160 | 2:05 | 5/8/15/21 | 41 |
| 227 | Unbreakable Tie (OP ver.) | – | – | 160 | 1:36 | 5/8/13/20 | 42 |
| 228 | The Snow Queen (ATLUS Tsuchiya Remix) | – | – | 130 | 3:10 | 4/9/15/21 | 43 |
| 229 | Will Power | 209 Goro | 201, 206, 208, 210 | 144 | 2:43 | 5/9/16/22 | 44 |
| 230 | Beneath the Mask | 212 Lavenza | 111, 112, 116 | 74 | 3:08 | 4/9/16/22 | 45 |
| 231 | Opening (OP ver.) | – | – | 142 | 1:31 | 4/8/16/20 | 46 |
| 232 | Shadow World (OP ver.) | – | – | 116 | 1:33 | 3/8/13/19 | 47 |
| 233 | Best Friends (OP ver.) | – | – | 145 | 1:37 | 4/7/14/19 | 48 |
| 234 | Break Out Of... (OP ver.) | – | – | 175 | 1:35 | 5/8/14/21 | 49 |
| 235 | Maze of Life (OP ver.) | – | – | 175 | 1:34 | 4/8/15/21 | 50 |
| 236 | Changing Me | – | – | 96 | 6:00 | 3/7/13/19 | 51 |
| 237 | Wake Up, Get Up, Get Out There (OP ver.) | – | – | 127 | 1:36 | 3/7/14/18 | 52 |
| 238 | Break In To Break Out (OP ver.) | – | – | 140 | 1:30 | 4/8/14/19 | 53 |
| 239 | The Whims of Fate (P-SOUND BOMB 2017) | – | – | 122 | 3:20 | 3/8/14/20 | 54 |
| 240 | Life Will Change (Game Symphony Japan) | – | – | 134.3 | 4:32 | 4/9/14/21 | 55 |
| 241 | Infinity (ED ver.) | – | – | 115 | 1:34 | 3/8/14/20 | 56 |
| 242 | Groovy | – | – | 178 | 3:41 | 5/8/15/21 | 57 |
| 243 | Pursuing My True Self (OP ver.) | – | – | 119 | 1:25 | 4/7/15/21 | 58 |

### Song record

`646f80` in P3D (`64af90` in P5D) holds 5 languages × 4 groups × {table address, count}. A record has `38` bytes and is at
index `n` of its group (index 0 is empty; 44 entries for groups 1 and 2).

| Offset | Type | Meaning |
| --- | --- | --- |
| `0` | u64 | Name, not shown: titles are pictures |
| `8` | u32 | Flags, below |
| `c`, `10` | f32 | BPM; the second differs only for 118 |
| `14` | u32 | 0, or 30–90 for some songs; meaning not known |
| `18` | f32 | Length in seconds |
| `1c` | 4 × u8 | Levels for easy to All Night |
| `20` | u32 | Main dancer, 0 for a movie |
| `24`–`2f` | u16 | Not identified |
| `30` | u32 | Partners, one bit for each slot. Bit 0 is set in all dancer songs but the finales |

| Flag | Meaning |
| --- | --- |
| `80`, `40` | Persona 5, Persona 3 |
| `10` | Has dancers |
| `8`, `4` | Normal dance song, finale with the full cast |
| `2` | Add-on. The port sets it on the other disc's songs, which lists them after the game's own |

So `58`/`98` is a dance song of the disc, `54`/`94` a finale, `40`/`80` a movie, `5a`/`9a` an add-on with a dancer and
`42`/`82` an add-on movie.

## Difficulties and modes

| Value | Difficulty | Command |
| --- | --- | --- |
| 0 | Easy | `easy` |
| 1 | Normal | `normal` |
| 2 | Hard | `hard` |
| 3 | All Night | `allnight` |

| Mode (`params+16`) | Meaning | Bit in the modifiers |
| --- | --- | --- |
| 0 | Play | – |
| 3 | View Perfect Play (`perfect`) | `08000000` |
| 4 | Choreography Mode; not for the finales, which crash in it | `80000000` |
| 5 | A start from `18a7f0`; purpose not known | – |

## Modifiers

CUSTOMIZE stores one bit for each modifier in the first word of an `18`-byte block. The records are at `646970` (P5D
`64a980`), `14` bytes each: +0 type (1 support, 2 challenge, 3 for `maxgauge` only), +4 always 1, +8 bit,
+c bits it excludes, +10 text number (`1625` on, in the order below). The names are the ones `play` accepts; the
effects are the game's help texts.

| Name | Bit | Effect | Excludes |
| --- | --- | --- | --- |
| **Support** | | | |
| `nofail` | `2` | The dance continues with an empty gauge | `combofail` |
| `lowpenalty` | `8` | Smaller gauge penalties | `combofail` |
| `ringboost` | `10` | Extra gauge boost from Fever Rings | `maxgauge` |
| `feverboost` | `4` | Extra gauge boost during Fever Time | `maxgauge` |
| `autofever` | `20` | Fever Time starts by itself | `maxgauge` |
| `goodcombo` | `40` | GOOD does not break the combo | – |
| `autoscratch` | `100` | Scratches play by themselves | `scratchmiss` |
| `anybutton` | `1` | Any button hits any note | – |
| `autogauge` | `200` | The gauge fills by itself | `maxgauge` |
| **Challenge** | | | |
| `mirror` | `20000` | Note positions are mirrored | – |
| `fast` | `100000` | Very fast notes | `slow`, `invisible` |
| `slow` | `200000` | Very slow notes | `fast`, `invisible` |
| `wave` | `400000` | The note speed fluctuates | `invisible` |
| `waver` | `800000` | The note paths waver | `invisible` |
| `fadeout` | `40000` | Notes fade out | `invisible` |
| `fadein` | `80000` | Notes fade in | `invisible` |
| `random` | `10000` | Random note paths | – |
| `invisible` | `8000` | Invisible notes | `fast`, `slow`, `wave`, `waver`, `fadeout`, `fadein`, `speedchange` |
| `noimmunity` | `4000` | No immunity during Fever Time | `combofail` |
| `scratchmiss` | `2000` | Missed Scratches count as MISS | `autoscratch` |
| `smallboost` | `400` | Much smaller gauge boosts | `maxgauge` |
| `combofail` | `10000000` | Game over when the combo breaks | `nofail`, `lowpenalty`, `noimmunity` |
| `maxgauge` | `20000000` | Full Hype Gauge that gives no boost | `ringboost`, `feverboost`, `autofever`, `autogauge`, `smallboost` |
| `speedchange` | `800` | The note speed changes during the song | `invisible` |

The other words of the block hold the note speed and the other values of CUSTOMIZE; they are not mapped yet. `c2770`
reads the saved block and `c27c0` writes it.

## Add-ons

Both games share the numbers 1–69; the folder of a pack ends in `DLCD` and the number. The base game only knows its own
sets, and the port fills the other game's empty slots.

| Number | Game | Content |
| --- | --- | --- |
| 1 | P3D | Atlus Selection costumes |
| 2 | P3D | P4A/AU costumes |
| 3 | P3D | Virtua Fighter costumes |
| 4 | P3D | Featherman costumes |
| 5 | P3D | Race Queen costumes |
| 6 | P3D | WEGO costumes |
| 7 | P3D | Original Crossdressing costumes |
| 8 | P3D | P4A/AU costumes, alternate colour |
| 9 | P5D | Atlus Selection costumes |
| 10 | P5D | Catherine costumes |
| 11 | P5D | Yakuza costumes |
| 12 | P5D | Featherman costumes |
| 13 | P5D | Race Queen costumes |
| 14 | P5D | WEGO costumes |
| 15 | P5D | Original Crossdressing costumes |
| 16 | P5D | Futaba's Shujin Academy uniform and loungewear |
| 17 | P5D | Protagonist's Life in the Attic set |
| 18 | P5D | Heeho's school uniform (Morgana) |
| 19 | P5D | Sonic suit (Morgana) |
| 20, 21 | P5D | Trish costume, Persona and Persona 2 versions (Morgana) |
| 22 | P5D | Gouto-Douji costume (Morgana) |
| 23–40 | Both | Songs 126–143: song = number + 103 |
| 41–58 | Both | Songs 226–243: song = number + 185 |
| 59 | Both | Special head accessories |
| 60 | Both | Picaresque Mouse accessories |
| 61–64 | Both | Chibi accessories: Investigation Team, SEES, Phantom Thieves, Velvet Room with Zen and Rei |
| 65 | Both | Special wing accessories |
| 66, 67 | P3D, P5D | Coloured wigs |
| 68, 69 | P3D, P5D | Coloured contact lenses |

25–28, 44 and 45 also bring a dancer (112, 113, 115, 110, 209, 212), and all of these but 25 bring outfits.

Slots are at `625b70` (P5D `629b70`), 5 languages × 70 × `30` bytes: +0 name, +8 kind (1 costumes, 6 songs, 2
accessories, 3 wigs, 4 lenses), +c flag for "announced" (`1910` + number), +10 title, +18 installed, +20 list of
items to announce, +28 their count.

## Items

An item is `category << 12 | index`. The table `599c00` (P5D `59dc00`) has {address, count} for each category; a record has `3c` bytes.

| Category | IDs | Count | Content |
| --- | --- | --- | --- |
| 0 | `0000`– | 18 | Not identified |
| 1 | `1000`– | 512 | Costumes. Those of the P3 dancers start at `1001`, of the P5 dancers at `1101`. The index is not the dancer's `n` (`1009` is Shinjiro's); use `c2970` for the default |
| 2 | `2000`– | 3350 | Accessories |
| 3 | `3000`– | 231 | Hair. `3000` stands for the costume's own |
| 4 | `4000`– | 262 | Contact lenses |
| 5 | `5000`– | 340 | Wigs |

| Offset | Meaning |
| --- | --- |
| `0`, `1` | Bytes: title (1 P3, 2 P5, 3 both), category |
| `8` | Flags: 1 unused, 4 add-on; `2`, `20` and `40` not identified |
| `c` | Dancers who can wear it: bit `n` is dancer `100 × title + n`. Bits from `80000` on have another, unknown meaning |
| `10` | Add-on number with flag 4 |

The two games name different packs for the same wig and lens items: P3D 66 and 68, P5D 67 and 69 for both casts. An item that is
not an add-on is owned when [its flag](#progress) is set in the save (`cf380`).

## Progress

The save keeps progress as bits: flag `id` is bit `id & 1f` of word `id >> 5`. The address of the words is at `7eacd0` (P5D `7eed50`),
the number of flags 8 bytes later. `games/p3d/p3d_progress.c` uses all of this.

| Flags | Meaning |
| --- | --- |
| `100 + n`, `200 + n` | Song `1xx`, `2xx` played (`1a9cc0` sets, `1a9e80` asks) |
| `300 + number` | Item owned. The number runs over all categories; they start at `0` (costumes), `1ea`, `f00`, `fe7` and `10ed` (`c6ef0`) |
| `1658 + 8n + k`, `17b8 + 8n + k` | Partner `k` of song `1xx`, `2xx` (`19ff50` asks, `1a0280` sets) |
| `160f` | The All Night difficulty is open, for all songs |
| `1bf0` | The port's "Open all songs". `1a21` to `1b7c` are the crowns of the songs, from the table at `4263c0` |

- **Songs** have no flag. `1a9700` (P5D `1ac1f0`) asks for the records of up to four earlier songs. Table `64fb00` (P5D `653b10`):
  87 × `20` bytes of {song, flags (1 none, 2 always open, 8 add-on), ..., songs before it at `10`}.
- **Counters** are `180` u32 at `7eace0` (P5D `7eed60`): `1a` most modifiers at once, `1b` and `1e` modifiers unlocked, `1c` combos added
  up, `1d` perfects. The games use those up to `158`. The port keeps the other title's totals in `160` (combos), `161`
  (perfects), `162` (modifiers), `163` (flags `163e` to `164a`), `164`–`165` (ranks, u16 each) and `166`–`17e` (outfits worn).
- **SOCIAL events** are in one table per title, `20` bytes each, 8 for each character: P3 `63aea0`, P5 `63bfa0` in P3D;
  `63eeb0` and `63ffb0` in P5D. `0` is the flag "unlocked", `4` the flag "new"; an event is seen when it is unlocked and not
  new (`129ff0`). Three flags after the last event's belong to the character. `128790` tests the conditions.
- **Modifiers** of CUSTOMIZE are unlocked by SOCIAL events that have been seen (`177d60`).

## Screens and buttons

Names for the commands `wait`, `gone` and, where a cursor is shown in `state`, `select`:

- Start: `title screen`, `main menu`, `system menu`, `save / load menu`, `config menu`, `config menu OK`, `tutorial list`, `staff roll`
- Songs: `song list`, `sort menu`, `costume and partner menu`, `dancer entries`, `costume slots`, `costume list`,
  `game settings menu`, `game mode menu`, `custom menu` (CUSTOMIZE), `custom menu OK`, `start / return`
- Dance: `dance scene`, `note input`, `pause button`, `result screen`
- Collection and social: `collection menu`, `collection character list`, `character viewer menu`, `viewer outfit list`,
  `viewer pose list`, `viewer voice list`, `score list`, `social character list`, `social event list`
- Windows: `notice window`, `message window`, `choice window`, `yes/no choice`, `button legend`, `other screens`

P3D's main menu is 0 DANCING!, 1 TUTORIAL, 2 SOCIAL, 3 COLLECTION, 4 CONFIG, 5 SYSTEM and 6 QUIT (added by the port).

| Button | Bit | Button | Bit | Button | Bit |
| --- | --- | --- | --- | --- | --- |
| `right` | `1` | `circle` | `10` | `l1` | `100` |
| `left` | `2` | `square` | `20` | `r1` | `200` |
| `up` | `4` | `triangle` | `40` | `options` | `4000` |
| `down` | `8` | `cross` | `80` | `touchpad` | `8000` |

These are the port's bits for commands, not the PS4's.

## Addresses in both games

| P3D | P5D | What |
| --- | --- | --- |
| `646f80` | `64af90` | Song groups |
| `646970` | `64a980` | Modifiers |
| `599c00` | `59dc00` | Items |
| `625b70` | `629b70` | Add-on slots |
| `44d760` | `451b20` | Selectable dancers |
| `906620` | `90a6a0` | Language, 0 English to 4 Spanish |
| `58cb0` | `5bdf0` | Song → dance ID |
| `5be90` | `5efd0` | Creates the dance (parent, [params](p3d-functions.md#starting-a-song)) |
| `19fb80` | `1a2670` | Song → its record |
| `19fe10` | `1a2900` | Record → main dancer |
| `c8720` | `cb860` | Dancer → slot |
| `c8790` | `cb8d0` | Slot → dancer |
| `c2970` | `c5ab0` | Dancer → default costume |
| `c2770` | `c58b0` | Reads the saved modifiers |
| `1aa370` | `1ace60` | Creates the music select |
| `1aabb0` | `1ad6a0` | Updates the music select |
| `140bd0` | `143e90` | Creates the main menu |
| `1f2b20` | `1f5610` | Task → its work; needs the task as its argument |
| `1f61e0` | `1f8cd0` | Stops the music |
| `1fef40`, `1ff350` | `201a30`, `201e40` | Screen fader and whether it is done |
| `14f0a0`, `14fb20`, `14f4b0` | `154dc0`, `154f80`, `154d80` | Screen wipe of the menus: task, closed, remove. The two games use different wipes |
| `20b930` | `20e420` | Binds an archive |

All hooked addresses are in the [hook index](p3d-hook-index.md).

## Environment variables

For development. Settings that users can also change are in
[settings and controls](../user/settings-and-controls.md).

| Variable | Effect |
| --- | --- |
| **Files** | |
| `PS4_APP_DIR` | The game folder |
| `PS4_CONFIG_PATH`, `PS4_SAVEDATA_DIR` | Another settings file; another save folder |
| `PS4_ADDCONT_DIR` | Add-ons of the game |
| `PS4_OTHER_GAME_DIR`, `PS4_OTHER_ADDCONT_DIR` | The other game's folder and its add-ons |
| `PS4_PERSONA4_DIR`, `PS4_PERSONA4_DLC_DIR`, `PS4_PERSONA4_JAPANESE_DIR` | Persona 4's folder, its add-ons and a copy with Japanese voices |
| **Control** | |
| `PS4_DEV_CONTROL` | File with [commands](testing.md#controlling-the-game) |
| `P3D_DEV_SONGS=118,218` | Lists only these songs |
| `P3D_DEV_START=config` | Opens CONFIG at the start |
| `PS4_PAD_SCRIPT`, `PS4_MOUSE_SCRIPT`, `PS4_MENU_SCRIPT` | Timed input for the pad, the mouse and the port's menu |
| `PS4_HOST_PAUSE_SCRIPT` | Timed pauses, as when an app goes to the background |
| **Settings for one run** | |
| `PS4_RENDER_HEIGHT`, `PS4_WINDOW_HEIGHT`, `PS4_FULLSCREEN` | Picture and window size |
| `PS4_FRAME_RATE_CAP` | 30, 60, 120 or 240 |
| `PS4_NEO_MODE` | PS4 Pro mode |
| `PS4_PERF_OVERLAY`, `PS4_METAL_HUD` | Frame rate counter; Apple's Metal HUD |
| `PS4_RECOMP_HEADLESS`, `PS4GPU_HEADLESS` | No dialogs; no window for the GPU library |
| **Traces** | |
| `PS4_FRAME_TIME_TRACE=1`, `PS4GPU_PRESENT_STATS=1`, `PS4GPU_PRESENT_TIMING=1`, `PS4GPU_STATS=1` | Frame times and GPU statistics in the log |
| `PS4_AUDIO_TRACE`, `PS4_VIDEODEC_TRACE`, `PS4_VIDEOOUT_TRACE`, `PS4_NP_TRACE`, `PS4_MOUSE_DEBUG` | The part they name |
| `PS4GPU_VK_VALIDATION`, `PS4GPU_LOG_LEVEL` | Vulkan validation; log level of the GPU library |
| **Captures** | |
| `PS4_SCANOUT_DUMP_DIR`, `PS4_SCANOUT_DUMP_EVERY` | Pictures of the game's output |
| `PS4GPU_PRESENT_DUMP_DIR`, `PS4GPU_PRESENT_DUMP_EVERY`, `PS4GPU_PRESENT_DUMP_MENU`, `PS4GPU_RAW_DUMP_DIR` | Pictures from the GPU library |
| `PS4_AUDIO_CAPTURE_DIR` | Sound |
| **iOS** | |
| `PS4_IOS_LOG_FILE=0` | Log to the console, not to a file |
| `PS4_ADDRESS_BUDGET_GIB` | Pretends a smaller address space |

`PS4_GCN_*`, `PS4_GPU_*` and `PS4_GRAPHICS_CAPTURE_DIR` belong to the older Metal renderer.

## Not known yet

- Fields marked above, song group 3, item category 0 and the rest of the CUSTOMIZE block
- Social events, scores and trophies: no table is mapped
- The meaning of each `cc3a0` ("which game") call site; see [towards one game](combined-games.md#towards-one-game)

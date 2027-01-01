# toki-batch: Toki を JSON 行で使う窓口

[NyaanNyaan/Toki](https://github.com/NyaanNyaan/Toki) v0.2.0（6bce903、CC0）の非公式の fork。改造は枝 `tsume/batch` にあり、上流とは関係なく [Tsume.Quest](https://tsume.quest) の作問と判定（TSUME）のために作った。この枝で足した分も CC0。コードと文書は Claude Code（AI）が書いた。
規約は `none`・`toki`・`tsume` の 3 つ。`tsume` では、主線の周りと解の木も返す。
不具合は、上流ではなくこの fork に知らせてほしい。

## ビルド

- CMake: 上流の手順のまま `toki-batch` もできる（`src/tsume/batch.cmake`）。
- CMake が無い Windows: `bash src/tsume/build-win.sh NAME`（llvm-mingw）。`-UNDEBUG` を足すと、上流の assert が全部有効になる。

上流のファイルの差分は、`solver.hpp`・`solve.cpp`・`usi.cpp`（`PAWN_ROUTE_MODE` と friend）、`CMakeLists.txt`、それと `board.hpp`・`board.cpp`・`engine.hpp`・`analysis.cpp` の `switches`（規約の旗）。`idle.hpp`・`idle.cpp`（関与しない駒）は新しいファイルで、エンジンだけに依り、旗や JSON の窓口には依らない。ほかに `proof.cpp`: 証明手順の記録の上限を、表の大きさによらず同じにした（上流では 512 MiB を超える表で 4 分の 1 になる。Toki#7）。
`pawn_route.hpp`・`pawn_route.cpp`（打歩詰の打開）と `check_depth.hpp`・`check_depth.cpp`（王手が続く回数）も同じ。USI のエンジン `toki` には、打開を知らせる `PAWN_ROUTE_MODE`（既定 false）を足した（例: `info string 打歩詰の打開　1手目 ▲３一飛成 なら3手目 ▲１三歩打 が打歩詰`）。
旗が全部切れているとき（`rulef` が `none`・`toki`）の答えとノード数は、旗を入れる前と同じ。

## 使い方

```
toki-batch hash=256 nodes=20000000 rulef=none in=q.jsonl out=a.jsonl
```

引数は `hash`（MB、1〜2048、既定 256）、`nodes`（既定 0 = 無制限）、`rulef`、`in`、`out`、`threads=1`。知らない引数は標準エラーに書いて終了コード 2。
KH の呼び方 `EXE "tsume-batch hash=…" , quit` でも動くので、判定ドライバの `engine.py` は実行ファイルを替えるだけでよい。
1 行 1 問、答えは問いの順に 1 行ずつ。空行は飛ばし、`end` か入力の終わりで終わる。

| 問いの欄 | 意味 |
| --- | --- |
| `id` | そのまま返す |
| `sfen`, `moves` | 局面。`moves` は合法手だけ（打歩詰・二歩・行き所のない駒は誤り） |
| `nodes` | 予算（10^12 まで。0 か省略で無制限）。**1 問の全体の上限ではない**: 詰みの探索、手順・手数の計算、`region`、`graph`、`yozume`・`hasYozume` の王手 1 つ、`inert` の駒 1 枚のそれぞれが、この数まで使える |
| `maxlen` | この手数以内に詰むか。手数は根からで、`multipv` では王手も数える |
| `post` | `None`（既定）か `MinLength`（最短まで） |
| `multipv` | `"all"` だけ。根の王手を USI のバイト順に 1 手ずつ、それぞれ 1 問として解く |
| `rulef` | `"none"`（`0` も同じ。応手を全部数える。KH の `rulef=0`）か `"toki"`（上流の標準の規約） |
| `rulef: "tsume"` | TSUME の規約 F（0.21.0）。Toki の無駄合との違いは、移動合がいつも有効なことと、手数だけを比べて駒余りを見ないこと |
| `shortRecapture` | `toki` と `tsume`。玉がすぐ取り返す短い変化の例外を使うか（既定は `toki` で true、`tsume` で false）。ほかに `movingBlocks`（移動合も無駄合になり得るか）と `surplusTies`（同じ手数なら駒余りを比べるか）。どちらも既定は `toki` で true、`tsume` で false。`tsume` で例外を使うと `graph` は断る。`recaptures` は例外が効いた回数で、1 問の全部の探索の合計 |
| `replies` | 玉方の根で、無駄合 `futile` と最長の有効な応手 `longest` を返す（`post=MinLength`、`multipv` なし） |
| `region` | 攻方の根で、主線 `line`、最終手の局面の詰む手の全部とその後の攻方の持駒 `finalMates`、主線の周りの局面 `region` を返す（`post=MinLength`、`multipv` なし） |
| `listMoves` | `rootMoves` に合法手（攻方は王手）の一覧 |
| `keepTable` | 前の問いの表を使う。`none` が続き、`ufz` が同じで、図の駒の総数（盤と両方の持駒、成駒は戻して数える）も同じときだけ効く。`tableKept` に実際に使ったかを返す（最後に通常の探索をした問いの表。`checkDepth` と、入力の誤りで断った問いは表を変えない） |
| `graph` | `tsume` で、攻方の根の解の木 `solution` を返す（`post=MinLength`、`multipv` なし）。下を参照 |
| `yozume` | `tsume` で、余詰（正しくない王手のうち詰む手）の一覧を返す（`post=MinLength`、`multipv` なし）。下を参照 |
| `hasYozume` | `tsume` で、余詰があるかだけを `yes` / `no` / `open` で返す（同上） |
| `inert` | `tsume` で、詰みに関与しない盤上の駒 `inert` を返す（同上） |
| `ufzRoute` | `tsume` で、打歩詰の打開の順を返す（同上） |
| `screen` | `tsume` で、傷を安い順（駒余り、余詰、関与しない駒）に調べ、最初の 1 つ `flaw` で止める（同上） |
| `checkDepth` | 詰みではなく、王手が最大何回続くかを調べる。値は手数の上限（1〜99）。ほかの種類の問いとは一緒に使えない |
| `checkLine` | `checkDepth` と一緒に、いちばん長く続く王手の手順 `nomateLine` も返す |
| `firstFlaw` | 例外で許されない傷が 1 つ決まったら、残りの `hasYozume`・`yozume`・`ufzRoute`・`inert` を調べない。調べなかった物は欄が無く、`hasYozumeReason` などが `"flawed"` になる |
| `ufz` | `"forbid"`（既定、または false）か `"allow"`（または true）。`allow` は打歩詰で詰ませる手も合法とする（双方。攻方の玉がある図では、玉方の打歩詰も合法になる。下の「攻方の玉がある図」）。答えにも `"ufz":"allow"` が付く |

ほかの欄や値（`rulef` の 1・2、`pv` など）は `error`。黙って無視することはない。

答えの欄は KH と同じ（`verdict`、`state`、`nodes`、`rootOr`、`rootSfen`、`mateLen`、`mateLenMinimal`、`pv`、`pvComplete`、`mates` / `refuted` / `notWithin` / `unknown` / `errors` …）。足した欄は次のとおり。

- `engine`、`engineId`（commit）、`ruleF`（当てた規約）: 必ず付く。`toki` と `tsume` では、当てた `shortRecapture`・`movingBlocks`・`surplusTies` も付く。
- `reason`: `unknown` の理由。`nodes`、`depth`（4,096 手）、`memory`、`proof size`、`proof memory`。
- `lineReason`: 詰みは証明できたが、手順か最短の手数が出せなかった理由。このとき `mateLenMinimal` は false。`pvComplete` も false なら `mateLen` は無い。

`verdict` の `mate` / `nomate` / `notWithin` は証明できたものだけ。エンジンの内部の矛盾（同じ局面の詰みと不詰の証明が両方ある、手数の下限が上限を越える、など）は、途中のどの段でも吸収せず `error` にして理由を付け、エンジンを作り直して次の問いに進む。
`mateLen` は載せた手順の長さで、`mateLenMinimal` が false のときは最短の手数の上限でも下限でもない（玉方が最長に逃げた手順とは限らない。KH の `post=None` も同じ）。手数が要るときは `MinLength` か `maxlen` で聞く。
手順は返す前に 1 手ずつ並べ直し、終わりが詰みであることを確かめる。

### WebAssembly

`src/tsume/build-wasm.sh`（Emscripten。使い方はファイルの頭）で `build/wasm/toki.js` と `toki.wasm` ができる。1 回の呼び出しが 1 問で、答えは `toki-batch` の 1 行と同じ。

```js
const toki = await Toki();  // worker か node
const answer = JSON.parse(toki.ccall('tsume_ask', 'string', ['string', 'number'], [JSON.stringify(question), 64]));
```

2 つ目の値は表の大きさ（MB）で、最初の呼び出しの値を使い続ける。呼び出しは解き終わるまで戻らないので、画面とは別の worker で使い、途中で止めるときは worker ごと止める。

- 表の大きさは 128 MB まで（0 は 64）。範囲の外は `error`。メモリの上限は 512 MB で、余詰などを聞くと表をもう 1 組使う。60 図に全部の種類の問いを続けて出したときの最大は、表 64 MB で 212 MB、128 MB で 426 MB。主線の範囲が広い図では、64 MB でも 420 MB まで使うことがある。足りないときは `memory` と返る。
- `nodes` は必ず付ける。無いか 0 なら `error`。
- メモリが足りないときは `unknown`（`reason` は `memory`）か `error` で、次の問いは作り直した表で解く。
- スタックがあふれるなどして `ccall` が例外を投げたら、その module は使えない。後の呼び出しは、どれも「作り直せ」という `error` を返す。worker ごと作り直し、その問いは未決として扱う。
- 自分でリンクし直すときも、`build-wasm.sh` のリンクの旗（`--stack-first`、`-sSTACK_SIZE`、`-fwasm-exceptions`）を全部付ける。スタックを先頭に置かないと、あふれたときに静的な表を壊して、気づかずに誤った答えを出し得る。

### 答えを確定として使う条件

| 使いたい結論 | 条件 |
| --- | --- |
| 不詰 | `maxlen` なしで `verdict` が `nomate` |
| 最短の手数 | `mateLenMinimal` が true |
| 余詰なし | `hasYozume` が `no`。一覧なら `yozumeComplete` が true で、許されない別解が無い |
| 関与しない駒なし | `inertComplete` が true で、`inert` が空 |
| `screen` で傷なし | `flaw` の欄があり、値が null |
| 打開なし | `ufzRoute` の `complete` が true で、`has` が false |
| 王手の回数 | `exact` が true。ほかは下限 |
| `multipv` | 最上位の `mate` は、全部の王手が決まったという意味ではない。`unknown`・`errors`・`unsearched` も見る |

欄が無いのは「調べていない」で、「無い」ではない。`error` は未決として扱い、別のプロセスで聞き直す。

### 駒がそろっていない図

盤と両方の持駒を合わせて、玉のほかに 38 枚。足りなければ `menMissing` に枚数が付く。**エンジンは足りない駒を補わない**: 玉方の持駒を省いた図は、合駒の無い別の問題として解く（手数や余詰が変わる）。残りを全部玉方の持駒にする慣習の図は、渡す前に補う。`inert` と `screen` は駒がそろっていないと決まらないので、`error` で断る。

### 攻方の玉がある図

余詰（`yozume`・`hasYozume`）、`inert` は本来の規則で調べるので、攻方の玉があっても同じ意味になる。`ufz=allow` は違う。玉方の打歩詰も合法になるので、**`ufz=allow` の `nomate` から、本来の規則の `nomate` は言えない**（攻方の玉が無い図なら言える）。例: `5k3/4p2PB/5NKlr/5LLLB/9/9/9/9/9 b p 1` の `1b2c` は、本来は詰み、`allow` では `P*3b` で不詰。`ufzRoute` も双方に許した場合の比べなので、攻方の玉がある図では玉方の打歩詰が応手に入る。

## 主線の周り（`region`）

`region` は局面の配列で、先頭が根。根から、攻方は最短の王手の全部、玉方は最長の有効な応手の全部をたどって着く局面が、1 つずつ入る。

| 欄 | 意味 |
| --- | --- |
| `pos` | 局面（手数の欄なし） |
| `or`, `plies` | 攻方の番か、詰みまでの手数 |
| `moves` | `[手, 行き先の番号]` |
| `amari` | 同じ手数のまま、攻方が駒を余らせられるか |
| `clean` | ここから先が規約 C を満たすか |
| `main` | 主線の範囲に入るか（玉方の応手のうち、駒が余る変化を除いて着く局面） |
| `hand` | 詰んだ局面だけ。攻方の持駒（無ければ `-`） |
| `futile` | `replies` も付けたとき、玉方の局面の無駄合 |

主線は、自分と `clean` が同じ子のうち、USI の順で最小の手（末尾の `+` を外して比べ、同じなら成りが先）をたどる。出せないときは `regionReason` に理由が付く。局面の数の上限は `regionMax`（既定 20 万、100 万まで）で、越えると理由は `wide region`。手数は、主線が出せなくても返る。

## 解の木（`graph`）

`solution` は、TSUME のカタログに入れる解の木と、木全体の数え上げ。形は KH の fork の `graph=true` の答えと同じ（説明は KH の fork の `docs/tsume/graph.md`）。

- 合法な王手の全部と、無駄合を除く合法な応手の全部が入る。最長でない応手も詰みまでたどる。正解でない王手には、逃れる応手（長く詰む手なら最長の応手）が 1 つ付く。
- 節は「残りの手数の上限と局面」の組で 1 つ。`id` は作った順。
- `defenseCoverageVerified` は、玉方の局面ごとに、合法な応手の一覧を別の作り方でもう 1 度作り、木の手と同じだったときだけ true。
- `nodesKind` は `"toki"`。`nodes`・`totalSearchNodes` は木を作るのに使った探索ノードで、KH の値とは比べられない。 **`nodes` の値を変えると、木が同じでもこの 2 つは変わる**（前の段で確かめた分を使い回すため）。
- 予算は `nodes` で、詰みの探索・手順とは別に、木にも同じ数を使える。`graphNodes` が使った数、`graphSize` が木の局面の数。
- `line` は主線。`region` も付けたときは、2 つの主線が同じことを確かめる。
- 出せないときは `graphError`: `budget`、`nodeCap`（20 万局面）、`noMate`、`noLength`、`defenceRoot`、`mainLineMismatch`、`whiteAttacks`（後手が攻める図は未対応）。

## 余詰の一覧（`yozume`）

主線の範囲（`region` の `main`）の攻方の局面のうち、残り 3 手以上のものを根から順に全部。

| 欄 | 意味 |
| --- | --- |
| `pos`, `plies`, `checks` | 局面、詰みまでの手数、王手の数 |
| `mates` | `{move, mateLen, pv}`。正しい手（`region` の `moves`）でないのに詰む王手。手数の上限は無い。どれもこの局面の手数より長い |
| `unknown` | 予算の中で決まらなかった王手 |
| `illegalPawnMates` | 打歩詰なので指せない王手（あるときだけ） |

- どこにも無い王手は、正しい手か、詰まないと証明した手。詰むかどうかには無駄合も応手に数える（`rulef=none` と同じ問い）。
- `mateLen` は `pv` の長さで、最短とは限らない。手順が出せないときは 2 つとも無い。
- 同じ手数の別の手は `region` の `moves` が 2 つ以上であることから読む。成・不成や打つ升の違いを許すかどうかは、呼ぶ側が決める。
- 予算は王手 1 つにつき `nodes`。`yozumeVisited` は全部の王手を調べたか（`firstFlaw` で止めると false）、`yozumeComplete` はそのうえ `unknown` が 1 つも無いか、`yozumeNodes` は使ったノード数。

## 余詰があるかだけ（`hasYozume`）

- `"yes"`: 例外で許されない別の詰みが 1 つ決まった。`yozumeWitness` に `{pos, plies, moves, why}`。`why` は `longer`（`moves` の王手は正しい手ではないのに詰む）か `sameLength`（`moves` の手がどれも正しく、1 つの手と見なせない）。
- `"no"`: 範囲の王手は、正しい手か、許される別手か、詰まないと証明した手だけ。
- `"open"`: 決まらない。`yozumeOpen` は予算切れの王手。`yozumeDrops` は、同じ線の上に走り駒を打つ手が 2 つ以上正しい局面で、後で合流するか（遠打の非限定）は呼ぶ側が決める。
- 許す別手: 成・不成の両方が正しく、どちらにも同じ応手の全部がその駒をすぐ取るとき。1 手詰では、詰ます手が全部同じ駒のとき。3 手以上の図の最終手の別手は、余詰に数えない（駒が余るかは `finalMates` で分かる）。
- 速くするための作り: まず `region` だけで決まる物を見る。残りの王手は、小さい予算（300 ノード）で一巡し、残った物だけ予算を 300 倍にして繰り返す。最後は `nodes`。同じ局面は 1 度だけ聞き、表は次の問いへ引き継ぎ、手順は作らない。
- `hasYozumeQuestions` は詰みの問いの数、`hasYozumeNodes` はそのノード数。

`screen` は `hasYozume` と `inert` を一緒に聞き、`flaw` に最初の傷を返す。`verdict` が `mate` なら `flaw` は必ずあり、最短手数か主線の範囲が決まらなければ `"open"`。`amari`（主線で駒が余る）、`finalAmari`（最終手の別手で駒が余る）、`yozume`、`inert`、`open`（決まらない物がある）、`null`（傷なし）。前の傷が決まれば、後の物は調べない。

## 関与しない駒（`inert`）

`[{"square":"1i","piece":"bP"}, …]`。攻方の駒が先で、それぞれ図の左上から右下の順。`piece` は先後（`b`・`w`）と駒（成駒は `+`）。玉は除く。次のどれにも当たらない駒を返す。

1. 解の中で動く、取る、取られる。
2. 解のどこかの局面で、玉の升か隣の升に利く。玉方の駒は玉の隣にいるだけでもよい。
3. 攻方の走り駒からこれらの升への利きを、ただ 1 枚で遮る。
4. 正しくない王手への逃れ（残りの手数以内に詰まない応手）で、玉方の駒なら動き、攻方の駒なら取られる。
5. 外して玉方の持駒にすると、いま指せない王手（二歩、升のふさがり、打歩詰など）が指せて、根から max(45, 手数) 手以内に詰む。

解は、残りの手数以内に詰む王手の全部と、無駄合を除く応手の全部。外した駒は玉方の持駒にするだけなので、図の駒は全部そろえて渡す（残りは玉方の持駒）。`inertUndecided` は決まらなかった駒で、理由が `inertReason` に付く。`inertVisited` は全部の駒を調べたか、`inertComplete` はそのうえ決まらなかった駒が無いか。`inertNodes` は使ったノード数。

## 打歩詰の打開（`ufzRoute`）

打歩詰が合法なら、もっと早く詰む順があるか。主線の範囲の攻方の局面（残り 1 手も含む）の王手のうち、`ufz=allow` なら根から主線の手数以内に詰み、しかも本来の規則より早く詰む物を探し、根からの手数が最も短い順を 1 つ返す。

`{"has": true, "complete": true, "route": {"length", "gap", "ply", "move", "mainMove", "kind", "relaxedLen", "pv", "endsPawnDrop", "pos", "path"}}`

- `length` は根からの手数、`gap` は主線の手数との差、`ply` は主線の範囲から離れる手の番号、`relaxedLen` は `move` からの手数。`path` は、離れる局面が主線の上に無いときの、そこまでの手順。
- `kind`: `dakai`（打開。正しい手がもっと早く詰むか、打歩詰の手そのもの）か `kaihi`（回避。本来は詰まないか遅い別の手）。
- 同じ長さなら、根に近い局面、主線の局面、USI の順で早い手を選ぶ。
- `pv` は、最善どうしの手順のうち、最後が歩を打つ手になる物があればそれ（`endsPawnDrop` は true）。false は、そういう手順が無いと調べ終えたとき（打歩詰は、もっと短い変化の中にある）。予算か局面の数（2,000）で打ち切ったときは null で、`endsPawnDropReason` が付く。`pv` は、そのとき見つけた別の手順か、戻せなければ null。`complete` は長さと最初の手についての印で、手順のことではない。
- 決まらなかった問いが答えを変え得るときは `complete` が false で、順が見つかっていなければ `has` は null。

## 王手が続く回数（`checkDepth`）

攻方がなるべく長く王手を続け、玉方がなるべく早く止めるとき、王手が何回続くか。王手も応手も合法手の全部（無駄合も数える）。詰みは無限大。同じ手順の中の前の局面（最初の局面も）に戻る手は数えず、そこで終わる。`rulef` と `post` は効かず、`ufz` は効く。詰みの探索も表も使わない。

- `checks`（回数）、`checkPly`（2×回数 − 1、0 回なら 0）、`exact`（もう 1 回は続かないと証明した）、`capped`（上限に届いた）、`budgetOut`（予算切れ。`checks` は下限）、`mate`（上限の中に詰みがあるか。決まらないうちに予算が切れたら null）、`nodes`（指した手の数）、`table`（憶えた局面の数）。
- `checkLine`: `exact` のとき、手順 `line`（王手と応手の組が `checks` 個）を返す。残り d 回の局面では、どの応手でも d−1 回以上続く王手を、打つ手、USI の順に試し、そのあとちょうど d−1 回になる不詰の応手を、前の局面に戻らない手、玉の手、USI の順に選ぶ。行き止まりなら戻る。最後の応手が前の局面に戻るときは `end` が `repetition`。
- 手順は、各局面の値をその局面から数え直して選ぶ。前の局面への戻りのせいで、そのような手順が無い図もある。そのときと、予算（1 つの問いにつき `nodes`、局面は 400 まで）が切れたときは `nomateLine` が null で、`nomateLineReason` が付く（手順が無いときは `no line`、予算切れは `nodes`）。
- 憶える局面は約 420 万まで。それを越えると、遅くなるだけで答えは変わらない。

## 決定性

1 問は 1 スレッドで解く。並列にするときは、問いを分けてプロセスを並べる。

時間では切らない。問いごとにエンジンを作り直すので、答えとノード数は前の問いに依らない（`keepTable` のときだけ依る）。表は小さく始めて伸ばすので、作り直しは軽い。

## KH と違う所

| 項目 | toki-batch | KH |
| --- | --- | --- |
| ノード数 | 数え方が違う。予算の値も難易度の式も流用しない | — |
| `mateLenMinimal` | いつも付く。1 手詰は `post` によらず true | `MinLength` のときだけ |
| 同じ手数の手順の選び方 | 最短の中では、攻方は駒が余る順、玉方は余らない順を選ぶ。**駒余りの判定（規約 C）にこの手順を使わない** | 別の選び方（主線は `pv=canonical`） |
| 二歩や行き所のない駒のある図、手番の側がもう王手をかけている図 | `error` | そのまま解く |
| 1 局面の手の数の上限 | 640 | 110（越えると `error`） |
| 深さの上限 | 4,096 手。越えたら `unknown` | 4,000 手 |

同じだと確かめた所:

- **`none` は KH の `rulef=0` と同じ。** 無駄合も手数に数える。Toki の値は「手数の 2 倍 − 駒余りなら 1」なので、手数だけ見れば最短は同じになる。
- **根の読み方**: 手番の側に玉が無ければ攻方。相手に玉が無いか、手番の側が王手されていれば玉方。双玉で先手が王手されている図は、先手を玉方として読む（Toki の USI は攻方として読む）。後手が攻める図は、盤を回して解き、手を戻して返す。
- **履歴**: `moves` より前の局面に戻る順も詰みと認める（Toki の USI は連続王手の履歴を引き継いで、戻りを除く）。
- **手の生成**: 打歩詰・二歩・行き所のない駒は除き、歩・角・飛・香の不成は全部入れる。
- **千日手**: 連続王手の千日手は、攻方の失敗。

## 試験

- `python tests/tsume/test_batch.py EXE [JOBS]`: 固定の図 105 と異常な入力。1 分以内。CMake があれば `ctest` でも走る。
- `python tests/tsume/test_batch.py EXE JOBS FIGURES.jsonl [NODES]`: 同じ性質（反転、逆順、`maxlen`、小さい予算、`multipv` と単独の問い、`keepTable`）を多くの図で。
- `python tests/tsume/brute.py EXE [COUNT [SEED [JOBS]]]`: 駒の少ない無作為の図で、手の生成から自前の全幅探索（5 手まで）と比べる。詰むか、最短の手数、`maxlen`、`ufz`、`hasYozume` の `no`、玉方の持駒だけが違う図の `keepTable`。打歩詰の禁止で答えが変わる図も、20 分の 1 ほど混ぜる。200 図で 2 分ほど。
- `python tests/tsume/compare_kh.py TOKI KH FIGURES.jsonl OUTDIR [JOBS [NODES]]`: KH との突き合わせ。
- `python tests/tsume/speed.py usi|batch FIGURES.jsonl ROUNDS NAME=EXE NAME=EXE …`: 足した旗を使わないとき、答えとノード数が前の版と同じで、遅くなっていないかの測定。旗を足すたびに流す。
- `node tests/tsume/test_wasm.mjs build/wasm/toki.js EXE`: WebAssembly 版と `toki-batch` の答えとノード数が同じか。
- `faults.exe [ROUNDS]`（`build-win.sh` が作る。CMake では `toki-faults`）: 表に反対の証明を入れる、探索の途中で矛盾・メモリ不足・予算切れを起こす、の 3 つで、矛盾が必ず `error` になり、そのほかで誤った確定の答えが出ず、次の問いがいつもの答えになるか。
- 上流の `tests/usi.py` は、オプションの数（`PAWN_ROUTE_MODE` を足して 8）だけを変えた。

`tests/tsume/cases.jsonl` の図 105 は、全部 TSUME の生成モデルと無作為の逆算で作った物。人間が創作した詰将棋、ほかの局面集、棋譜の局面は入れていない。

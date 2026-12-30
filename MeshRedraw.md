# Vrm Mesh Redraw

UE 5.8 の Windows / D3D12 / SM6 向け。Skeletal Mesh、Poseable Mesh、Vrm Poseable Mesh の子に **Vrm Mesh Redraw** を追加すると、親と同じ位置に、同じポーズでメッシュをもう一度描画できます。途中に Scene Component を挟んだ場合も、一番近い上位のスキンメッシュを使います。再描画を増やすには同じ親に複数追加します。

## 描画範囲（Bounds）

Redraw と Outline は **Rendering → Use Attach Parent Bound** が既定でオンです。スキンメッシュ直下に相対位置・回転をゼロ、相対スケールを 1 で配置すると、親と同じ範囲でカリングされます。親の Bounds だけが変わった場合も追従します。

中間の Scene Component に大きさがある場合は直親の Bounds を使い、半径がゼロの場合は上位のスキンメッシュの Bounds を使います。設定をオフにすると常に上位のスキンメッシュを参照します。輪郭の押し出し分は自動で加算されません。画面端で太い輪郭が消える場合は、参照先のメッシュの **Bounds Scale** を調整してください。

## 特定の部位だけ描画する

1. Redraw の **Material Slots** に親のスロット名を入れます。空欄で全スロットを選択します。**Exclude Slots** にある名前は常に除外します。
2. **Material Mode** で使用するマテリアルを指定します。
3. 必要に応じて Redraw に対して **Set Material** または **Set Material by Name** を呼び出します。個別指定が最優先です。None で解除できます。

| Material Mode | 個別指定がないスロット |
| --- | --- |
| Parent | 親の GetMaterial が返すマテリアル。親の Override Materials を含む |
| Common | Common Material。未指定なら描画しない |
| Overrides Only | 描画しない |

Parent で親と同じ MID を参照するとパラメータの変更も共有されます。Redraw だけ色を変える場合は専用の MID を作って割り当てます。親のマテリアルを差し替えて再取得したい場合は **Refresh Redraw** を呼びます。実行時に対象スロットを変えるには **Set Slot Filter** を使います。

## Vrm Mesh Outline で輪郭を描く

1. Skeletal Mesh の子に **Vrm Mesh Outline** を追加します。Redraw の機能を継承しているので、輪郭を描くだけならこのコンポーネント一つで動作します。
2. **Parent** は VRM4U の Asset List を検索し、インポート済みの **Outline Materials** を使います。自動取得できない場合は **Vrm Asset List** に指定します。スロット数と配列の長さが異なる場合は誤った割り当てを防ぐため自動適用を止めます。
3. インポート時の線幅や色を変更するには **Override Outline Style** をオンにします。**Outline Width** は MToon の線幅、**Outline Color** は色、**Outline Fade Distance** はフェード距離です。フェードなどの効果は使用するマテリアルの対応状況によります。
4. 全体を同じ設定で描く場合は **Use Builtin Outline** を実行します。**Common** に切り替わり、VRM4U 同梱の `MI_VrmMToonOptLitOutlineForce` がセットされます。手動で Common Material を指定することもできます。**Use Same Material** をオンにすると MID を一つにまとめ、スロット固有の ZOffset とマスクの転送を省きます。
5. 部分的に線を消すには **Exclude Slots** にスロット名、または **No Outline List** に 0 始まりの番号を追加します。**Set Material** の個別指定には指定したマテリアルをそのまま使用し、共通の色や太さは上書きしません。**Overrides Only** で個別指定のある箇所だけを描画できます。

親と子のいずれかに `M_VrmNone` またはその MI・MID を割り当てた箇所は、Redraw と Outline の追加描画から除外します。モードや個別指定を解決した結果が None の箇所も同様です。描画対象が全スロットからなくなると追加の SceneProxy は作られません。元のメッシュやアセットには変更を加えません。

**Set Slot Filter** や **Set No Outline List** で対象を変更しても、引き続き使う輪郭の MID は維持されます。個別にマテリアルを指定したスロットには自動 MID を作りません。個別指定を解除すると、そのスロットの輪郭が再び有効になります（除外中と Overrides Only を除く）。

**Refresh Redraw** では、親マテリアルと共有方式が同じ MID を再利用し、元のマテリアルのパラメーター、深度オフセット、輪郭の設定を適用し直します。自動生成した MID を直接編集した値はリセットされます。

## ライトチャンネル

Redraw と Outline にはそれぞれ **Lighting → Lighting Channels** があり、Blueprint の **Set Lighting Channels** からも変更できます。親と子に別々のチャンネルを設定し、対象ライトのチャンネルを合わせます。Unlit の場合は照明による変化がありません。半透明のチャンネル指定にはフォワードライティングが必要です。

## Custom Stencil だけに書き込む

プロジェクトの **Custom Depth-Stencil Pass** を **Enabled with Stencil** にします。Redraw の **Render in Main Pass** と **Render in Depth Pass** をオフにし、**Render CustomDepth Pass** をオンにして **CustomDepth Stencil Value** を指定します。半透明マテリアルの場合はマテリアル側でも Custom Depth への書き込みが必要です。同じピクセルで複数のフラグを保持したい場合は、各コンポーネントに異なる書き込みビットを割り当てます。

## 動作範囲

- 親の描画用 LOD、セクションの表示状態、VertexFactory、インデックスバッファを参照します。Mesh Deformer や GPU Skin Cache が生成した頂点を再利用します。インラインスキニングでは追加描画ごとに頂点シェーダーでスキニングします。
- 親のマテリアルの World Position Offset は頂点バッファに含まれません。必要に応じて再描画用マテリアルにも同じ処理を入れます。マテリアルは親の描画方式に合わせて Used with Skeletal Mesh、Morph Targets、Mesh Deformer の必要な Usage を有効にしてください。
- 親の描画データが取得できない場合、Nanite、CPU スキニングでは描画しません。Redraw 自身の相対オフセットは描画位置に使いません。追加描画ごとにドローコールとシェーダー実行の負荷がかかります。
- 自動テストは `VRM4U.Render.MeshRedraw` です。描画可能なエディタで実行します。起動引数 `-VrmRedrawMesh=`、`-VrmRedrawDeformer=` にオブジェクトパス、`-VrmRedrawMorph=` にモーフ名を指定できます。ステンシルのピクセル検査は `r.CustomDepth=3`、`r.CustomDepth.Order=0` で実行します。

## 実装時に確認した UE 5.8 ソース

以下は `Engine/Source/Runtime/` からの相対パスです。

| 確認した処理 | ソース |
| --- | --- |
| 親の描画オブジェクト取得と変形バッファの設定 | `Engine/Public/SkeletalMeshDeformerHelpers.h`、`Engine/Private/SkeletalMeshDeformerHelpers.cpp` |
| VertexFactory の選択と LOD ごとの表示情報 | `Engine/Public/SkeletalRenderPublic.h`、`Engine/Private/SkeletalRenderGPUSkin.cpp` |
| セクションごとのバッチ生成とマテリアルの Usage | `Engine/Private/SkeletalMeshSceneProxy.cpp`、`Engine/Public/PrimitiveSceneProxy.h` |
| スロットの上書きとメッシュの再登録 | `Engine/Classes/Components/MeshComponent.h`、`Engine/Private/Components/MeshComponent.cpp`、`Engine/Private/Components/SkinnedMeshComponent.cpp` |
| 親の Bounds の共有とローカル座標への変換 | `Engine/Classes/Components/SceneComponent.h`、`Engine/Private/Components/SceneComponent.cpp` |
| フレーム末の更新と描画への反映 | `Engine/Private/LevelTick.cpp`、`Engine/Private/Components/PrimitiveComponent.cpp` |
| スキンメッシュの Bounds のキャッシュと再計算 | `Engine/Classes/Components/SkinnedMeshComponent.h`、`Engine/Private/Components/SkinnedMeshComponent.cpp`、`Engine/Private/Components/SkeletalMeshComponent.cpp` |
| 描画先とステンシルの設定 | `Engine/Classes/Components/PrimitiveComponent.h`、`Renderer/Private/CustomDepthRendering.cpp`、`Renderer/Private/SceneVisibility.cpp` |
| Override の個別設定と一括解除 | `Engine/Classes/Components/MeshComponent.h`、`Engine/Private/Components/MeshComponent.cpp` |
| 自動テストでの MID の生成数確認 | `CoreUObject/Public/UObject/UObjectHash.h` |
| ライトチャンネルの適用 | `Engine/Private/Components/PrimitiveComponent.cpp`、`Engine/Private/PrimitiveSceneProxy.cpp`、`Engine/Classes/Engine/EngineTypes.h` |
| 輪郭用 MID の生成・パラメータ転送 | `Engine/Public/Materials/MaterialInterface.h`、`Engine/Public/Materials/MaterialInstanceDynamic.h`、`Engine/Private/Materials/MaterialInstanceDynamic.cpp` |

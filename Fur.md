# VRM4U Fur

UE 5.8 の Windows / D3D12 / SM6 用。Fin と Fuzz は個別にオン・オフできます。プラグインに同梱するコンテンツは `/VRM4U/Fur` にあります。

## 既存モデルへの追加

1. プロジェクトで Support Compute Skin Cache を有効にし、対象の Skeletal Mesh Component の Skin Cache Usage を Enabled にします。GPU の変形結果を出力する Mesh Deformer 使用時はその頂点を参照します。
2. メッシュの子として **Vrm Fur** を追加します。相対位置・回転はゼロ、スケールは 1 を推奨します。
3. **Material Slots** に対象のスロット名を指定します。空のときは全スロットが対象です。**Exclude Slots** が優先されます。顔や透過部分を対象に含めないようにしてください。
4. 同一スロットの一部だけに生やす場合は **Fur Mask** に UV0 の白黒マスクを指定します。白が対象、黒が除外です。
5. Details の **Fur → Preset** から Short、Plush、Long を選びます。既存のモデルをそのまま使う場合は Custom を維持してください。プリセットは選んだときだけ、長さ、分割数、密度、基準幅、Fuzz Strength、Inertia を設定します。Custom を選ぶと現在の数値を維持します。

### 普段の調整

| Fur | 効果 |
| --- | --- |
| Length | 長さ（ローカル cm）。編集時に 1 cm 以下で 1 分割、4 cm 以下で 2 分割、10 cm 以下で 3 分割、それを超えると 4 分割に設定。下毛は常に 1 分割 |
| Density | 元の三角形数に対する上毛 Fin の倍率。0 で上毛と下毛を停止。上毛は 1 セクション最大 131,072 枚 |
| Thickness | Fin の幅と板内の毛の太さを一緒に調整。1 が元の太さ |
| Variation | 毛の長さと幅のばらつき |
| Clumping | 毛束のまとまり |
| Undercoat | 下毛の量と相対長。0 で停止、1.5 が元の設定。1 セクション最大 262,144 枚 |
| Root Softness | 根元の広がり、透け方、暗さをまとめて調整。0.5 が元の設定 |
| Fuzz Strength | 地肌の微細な法線や粗さ、色、縁の反射。0 で停止 |
| Tip Color | 毛先の色倍率 |

| Motion | 効果 |
| --- | --- |
| Softness | 大きくするとバネと減衰が弱くなり、曲がる上限が増加。0.5 が元の設定 |
| Gravity | 重力による垂れ方 |
| Inertia | 移動したときの揺れの強さ |
| Wind | シーンの風と風源がない場合の風の共通倍率。1 が元の強さ、0 で両方停止 |

**Textures** と **Fur Advanced** は初期表示では折りたたみます。

- Textures には Fur Mask、長さを乗算する Length Mask、接線空間の方向を指定する Flow Map（RG、0.5 が中立、sRGB オフ）、任意の Strand Noise があります。ノイズ未指定時は手続き的に生成します。
- Fur Advanced には Exclude Slots、板内の本数を決める Strand Density、ローカル方向の Flow、Use Scene Wind、風源がない場合の Wind Direction、乱れを決める Turbulence、マテリアルの差し替えがあります。対象スロットの Subsurface Profile を自動判定し、その他のスロットでは既定で gltf_tex_diffuse を使います。
- 元の設定と Blueprint の互換性を保つため、旧係数をコンポーネント内に保持します。既存の無効フラグや、風・下毛の基準値が 0 で新しいスライダーが効かない場合は、**Legacy Fur Overrides** を開いて元の設定を確認できます。

### Blueprint と既存アセット

`Apply Fur Preset` は反映まで行います。個別設定の変更後は従来通り `Refresh Redraw` を呼びます。再生成時にバネの状態も初期化されます。C++ で長さに応じて分割数を自動設定する場合は `SetFurLength` を使います。保存済みの長さ、分割数、幅、密度はロード時に書き換えません。

Details の Thickness は `FurThickness` です。倍率を基準幅に、倍率の平方根を従来の `Thickness` に掛けます。Undercoat は 1.5 を基準とし、密度にはその比率、長さには 1 と比率の平均を掛けます。下毛の幅と動きは既存の相対倍率を使います。Softness は 0.5 から 1 にするとバネが 1/4、減衰が 1/2、曲げの上限が 1.5 倍になります。これらは描画設定を作るときに計算するので、値を往復しても元の係数には累積しません。

### VRM4U の SSSProfile

VRM4U の Subsurface Profile でインポートしたメッシュには、スロットに設定済みの MI を使います。対象のスロットごとに、コンポーネントで上書きされた MI も含め、親までたどって有効な Subsurface Profile を取得します。Fuzz と Fin の両方に同じプロファイルとテクスチャ、スカラー、色パラメータを渡します。既存のモデルや VRM4U の共通マスターは編集しません。

- Fuzz 有効時の地肌は `MI_VrmFurBaseSSSProfile`、上毛と下毛はその子の `MI_VrmFurFinSSSProfile` を使います。共通の `M_VrmFurBaseSSSProfile` は VRM4U の `MF_VrmMToonBase` を呼びます。
- 毛の MI は `UseFurFin` の静的スイッチをオンにし、毛先と影のマスク、毛の根元の暗さ、毛先の色、ワールド空間の頂点法線、前フレームの変位を設定しています。毛の Opacity Mask と SSS の Opacity は個別に処理します。
- 通常の Vrm Fur は Fuzz をオフにすると元の地肌を維持します。比較用の Vrm Fur Preview Actor だけは、Fuzz が無効な列や対象外の SSSProfile スロットも、Fuzz Strength を 0 にして同じ下地で描きます。
- 既存の SSSProfile 以外のスロットは従来の Fin Material を使います。元のマテリアルやプロファイルを実行中に更新したら Refresh Redraw を呼びます。

### 毛の法線補正

`/VRM4U/Fur/MF_VrmFurNormal` は毛のライティング用のワールド法線を返します。`M_VrmFurBaseSSSProfile` の UseFurFin が有効な分岐と `M_VrmFurFin` の Normal に接続しています。既存の標準 Fin は自動的に対象になります。Fuzz の地肌、毛の位置、速度、風、バネ、毛の抜き方は変更しません。

シエンナやガルネラの SSSProfile 版では、`/VRM4U/Fur/MI_VrmFurFinSSSProfile` の **Fur Normal → FurViewNormalCorrection** が初期状態でオンです。キャラクターごとに解除するには、子 MI でこの静的スイッチのオーバーライドを有効にして値をオフにし、対象コンポーネントの **Profile Fin Material** に設定します。オフのシェーダーは補正を省き、元の毛の頂点法線を使います。

毛のワールド法線 N と、ピクセルからカメラに向かう単位ベクトル V の内積が −0.2 未満のときだけ、ライティング用の法線を −N にします。ほぼ真横を向く毛はそのままです。カメラが移動してしきい値をまたぐ毛は、陰影が切り替わる場合があります。

従来の面法線との角度補正は廃止しました。`FurNormalStrength` と `FurNormalStartAngle` の設定は使用しません。以前に強度 0 で補正を無効にしていた場合は、新しいスイッチをオフにしてください。UV4/5 への面法線の転送を廃止し、展開版（`-VrmFurExpanded`）の UV は 1 頂点 48 バイトから 32 バイトになりました。独自の Fin マテリアルではワールド空間の Normal 入力を使用してください。

### WindDirectionalSource との連動

レベルに WindDirectionalSource を置いて矢印を風の進む方向に向けます。**Fur Advanced → Use Scene Wind** がオンのときは、上毛と下毛が風源の回転や Speed、Strength の変更に毎フレーム追従します。風源を動かすだけなら Refresh Redraw は不要です。Fin のバネに反映するため、Fuzz Only では毛は動きません。

- Fur 用の風量は Speed × Strength × Scene Wind Scale × Wind を基準にします。Strength は単独でも効きます。Min Gust Amount～Max Gust Amount を Wind Frequency で周期的に変化させ、基準量に対する追加の割合として使います。複数の方向風はベクトル加算します。Point Wind は対象外です。
- 有効な風源の Speed または Strength を 0 にするとその風は止まります。最後の風源を削除・無効化するとWind Direction と元の Wind Strength に戻ります。両方に **Motion → Wind** が掛かります。
- ガルネラのサンプルでは **WindDirectionalSource_Fur** を選び、Yaw を 0° から 180° に変更すると風が反転します。保存値は Yaw 0°、Speed 0.55、Strength 0.8、Min / Max Gust Amount 0.05 / 0.25 です。

### 毛の隙間を埋める設定

**Fur → Root Softness** で根元を広げます。幅の追加量は長さ方向の各頂点で毛先までの残りの割合の二乗に応じて減ります。**Fur → Undercoat** で短い毛を足します。上毛と下毛は個別に面積に応じてサンプリングするため、下毛の枚数を変えても上毛の配置は保たれます。上毛が枚数上限に達している部位でも下毛を追加できます。

下毛を止めるには Undercoat を 0 にします。Fuzz は独立して調整できます。

### 毛束の斑点を抑える設定

毛根を三角形内で均等に分散させ、Flow と重力の接線方向に合わせて毛と反射の向きを揃えています。毛先の反射が強い場合は 毛のマテリアルインスタンスで FinSpecular を下げてください。既定値は 0.18 です。

FinShadowLength はシャドウマップに影を落とす長さの割合です。既定値は 0.32 で、根元から 32% までに制限します。影による斑点が強い場合は値を下げ、毛束の陰影を強調する場合は値を上げます。表示する毛の長さは変わりません。

## 描画と制約

- 参照ポーズで面積を累積し、対象の三角形と毛根の重心座標を固定します。マスク分布は三角形の中心で近似し、最終的な表示判定には毛根ごとの UV を使います。細いマスクや UV の重複には注意してください。
- 変形後の頂点から毛根位置を計算します。毛根のローカル移動と親の剛体運動を合成し、加速度に応じて曲げます。GPU 上の履歴は毛束ごとに保持します。移動が 100 cm を超えたとき、長いフレーム中断、LOD の変更では履歴をリセットします。
- Redraw のスロット判定、描画可否、描画バッチの共通部分を利用します。Fin は独立した頂点列とインデックスを持ち、通常は Local Vertex Factory を拡張した専用の Vertex Factory で毛束を頂点に展開します。View Compensation は最初のビューを基準にします。
- Fin は両面 Masked です。Fuzz は Material Attributes を受け取る MF_VrmFurFuzz を通します。元のマスターやメッシュのアセットは変更しません。対象スロットはコンポーネント登録中に一時的に置換し、登録解除時に戻します。同じスロットに複数の Fuzz を重ねる使い方は対象外です。
- VRM4U の Opaque / Masked の MToon 用です。任意のマスターの静的スイッチ、透過、独自 WPO は引き継ぎません。インラインスキニング、CPU スキニング、Nanite、毛同士の衝突、自動密度 LOD は対象外です。Skin Cache が取れない場合は Fin が表示されません。
- 上毛 N 枚、分割数 S、下毛 M 枚に対し、生成頂点数は 2N(S+1) + 4M、三角形数は 2(NS+M) です。セクションごとに上毛と下毛を専用のシェーダーで別々に生成し、同じ描画バッチにまとめます。下毛の分だけ頂点、インデックス、バネの履歴、ピクセルの重なりが増えます。
- GPU 負荷は ProfileGPU の VRM.Fur / FinGenerate で生成パスを確認します。Base Pass、Depth、Shadow の負荷は別に比較してください。負荷が高い場合はまず Undercoat を 0.5～1 に下げ、必要に応じて Density を下げ、Cast Shadow の設定を確認します。

## サンプルと検証

開発プロジェクトの `/Game/FurSample` に次のマップを置きます。モデルやレベルはプラグインには含めません。

| レベル | 比較内容 |
| --- | --- |
| L_FurComparison | 左から Original、Fuzz Only、Fin Only、Fin + Fuzz。プレイ中は数字キー 1、2、3 で Short、Plush、Long に切り替え |
| L_Sienna_Fur | マスクを使ったスカートとブーツ。左から Short、Plush、Long |
| L_Galnera_Fur | WindDirectionalSource でなびくコートと尻尾。プレイ中は左右移動と一時停止を繰り返します |

比較はすべて同じ SSSProfile 系の下地と拡散色を使います。Original は Fin と Fuzz の強度がゼロの比較用です。Sienna の元アセットは Unlit なので、サンプルの MI_Sienna_SSSProfile の親を VRM4U の MI_VrmMToonOptSSSProfile にしています。Galnera はスロット名と元の MI の対応をサンプルレベルで揃えています。サンプルは既存の衣装デフォーマーの設定に依存しないように、モデル側の既定のデフォーマーをプレビューコンポーネントだけで無効にしています。

自動テストは `VRM4U.Render.Fur`、`VRM4U.Render.FurWind`、 `VRM4U.Render.MeshRedraw` です。開発用の -VrmFurAudit で各セクションの先頭の毛束の状態を読み出し、-VrmFurStillAir でプレビューの風と重力を切れます。読み戻しを有効にした状態の負荷は通常の測定には使いません。

## エディタと Simulate のマテリアル

Fur が生成した一時 MID はワールド複製の対象外です。そのまま複製するとメッシュコンポーネントのスロット指定が空になり、メッシュアセット側のマテリアルに戻ることがあります。エディタワールドでは BeginPIE で元のスロット指定に戻してからワールドを複製し、複製先はその指定から地肌と毛の MID を作ります。エディタ側は PostPIEStarted で再適用し、開始のキャンセルと終了時にも未復帰なら再適用します。

`L_Galnera_Fur` で Short、Plush、Long のコート（9）と尻尾（13）を確認しました。修正前は Simulate 開始時にコートの主テクスチャが OverCoat から LegParts に変わっていました。修正後はエディタ、Simulate、停止後で地肌と毛の計 12 組の親マテリアル、SSSProfile、スカラー値、ベクトル値、テクスチャ指定が一致しました。風や姿勢による陰影の変化は維持します。

`VRM4U.Render.FurSimulate` はサンプルメッシュにスロット指定を追加して Simulate を実行し、複製先と終了後のエディタで Fur の登録解除時に元の指定へ戻ることを検証します。

## Details での数値変更

数値のドラッグでは UE がコンポーネントを登録し直します。Fur はその間だけ地肌と毛の MID をスロット別に弱参照し、親マテリアルが一致すれば同じ MID にパラメーターを反映します。これにより、Details のマテリアル一覧がマウス移動のたびに作り直されるのを防ぎます。通常の登録解除時は引き続き元の地肌に戻します。

UE のオフスクリーンの Details ビューで RootAO を 35 回連続で変更しました。変更前後を含む 58 フレームで、再利用しない場合のスクロール位置は 0.343300 → 0.391909 → 0.343300、再利用時は 0.343300 のままでした。マウス入力の代わりに Interactive のプロパティ変更通知を使用しました。自動テスト `VRM4U.Render.Fur` は Length、RootAO の連続変更で MID の同一性と値の反映を確認します。

## Fin + Fuzz の描画とメモリの最適化（SSSProfile・視線方向の法線補正適用後）

- 通常描画の頂点入力を 12 バイトから 4 バイトに変更しました。毛束 ID と分割点を正確な整数で格納し、左右と履歴のアドレスは SV_VertexID から求めます。BaseVertexIndex は 0 が前提です。位置、半幅、法線、バネ履歴は FP32 のままです。
- 長さと毛流れのマップが両方とも未指定の場合、生成用の毛根レコードは 32 バイトから 16 バイトになります。乱数は同じシードから再現し、マテリアル用の UV と乱数は保持します。FurMask の分布は従来通りです。初期面積の累積計算は加算順を維持して共有メモリの同期を削減しました。
- 上毛と下毛の生成は別々の領域に書き込むため、この 2 回の dispatch 間だけ不要な UAV バリアを省きます。描画への遷移は維持します。下毛の 1 分割は展開し、長さマップ未指定時の白テクスチャ参照と、動的な接線がない場合の基底の読み出しを省きました。
- 標準の M_VrmFurFin と MI_VrmFurFinSSSProfile の直下の MID では、ShadowReplace が全域で 0 になる上毛の区間を影専用のインデックスから外します。既定の FinShadowLength 0.32 では 2、3 分割は根元の 1 区間、4 分割は 2 区間を残します。下毛は全て元のインデックスを再利用します。MID の値を伸ばして範囲が足りなくなった場合、独自マテリアル、マスク閾値が 0 以下の場合は全体を描きます。標準アセット自体の抜き方を変更する場合はこの判定も見直してください。
- インデックスの CPU 配列は転送後に解放し、RHI の再初期化時にはレイアウトから再構築します。影専用インデックスの追加分を含めたバッファ容量の削減見積もりは、シエンナで GPU 17.7 MiB、CPU 11.8 MiB、ガルネラで GPU 66.3 MiB、CPU 44.9 MiB です。論理サイズによる計算で、プールの確保量やプロセス全体の実測値とは異なります。

UE 5.8、D3D12 SM6、RTX 4070 Ti、エディタのオフスクリーン描画で、各サンプルの Short、Plush、Long を同時に表示しました。風あり、944 × 392、ScreenPercentage 100、TSR、固定時間刻み 1/30 秒で 180 フレーム目から 12 フレームごとに ProfileGPU を 40 回採取しました。以下はグラフィックスキュー各項目の中央値（ms）です。VRM.Fur は生成処理のみで、その他はシーン全体を含みます。各行は合算できません。

| 項目 | シエンナ 変更前 | 変更後 | ガルネラ 変更前 | 変更後 |
| --- | ---: | ---: | ---: | ---: |
| GPU 全体 | 3.2155 | 2.9380 | 6.5730 | 5.8155 |
| VRM.Fur | 0.1840 | 0.1530 | 0.7665 | 0.6915 |
| VelocityParallel | 0.2630 | 0.2380 | 0.8045 | 0.7100 |
| BasePass | 0.2915 | 0.2505 | 0.8460 | 0.7435 |
| ShadowDepths | 0.5730 | 0.4840 | 1.7505 | 1.4525 |

変更後の別起動で同じ 40 回の測定を繰り返した GPU 中央値は 2.9295 ms と 5.5875 ms でした。上毛と下毛の合計はシエンナが 388,515 束、ガルネラが 1,456,428 束です。BasePass と Velocity の描画数、プリミティブ数、頂点数は同一です。ShadowDepths の描画数は 7 → 9、43 → 47 に増えます。上毛単独の生成イベント時間はそれぞれ 0.082 → 0.103 ms、0.3305 → 0.388 ms に増え、下毛と合わせた生成時間は短縮しました。同期の変更後は各 dispatch の計測区間に重なりがあり得ます。

1920 × 1080 の比較画像では AA とモーションブラーを無効にし、風なしの全景・接写・背面で正規化 RMSE はシエンナが 0.225～0.540%、ガルネラが 0.073～0.121% でした。背面を同一版で再撮影した差はそれぞれ約 0.24%、0.57% です。風ありの全景は 1.12%、1.47% で、風の位相と時間依存の描画の影響を含みます。変更後の別起動で風ありを撮り直した差は 1.11%、1.49% でした。シエンナの接写では変更後同士でも、同じ撮影手順の別起動で 0.128%、撮影フレームを変えた場合は 0.533% の差が出ました。変更前後の 0.540% のうち撮影由来の差を厳密には分離できません。動作中の表示はバッファ可視化を含む画面で確認しました。生の Velocity 値の比較はこの測定には含みません。

VRM4U.Render.Fur の 5 件は成功しました。シエンナの展開版では FinShadowLength を 0.32 → 1 → 0.32 と切り替えて影の描画数が 9 → 7 → 9 になることを確認し、長さ・毛流れの両マップと 4 分割も試しました。

確認した UE 5.8 ソース（Engine/Source/Runtime 以下）

- `RHI/Public/RHIDefinitions.h`、`RHI/Public/RHIResourceUtils.h`、`RenderCore/Public/RenderResource.h`、`Engine/Private/DynamicMeshBuilder.cpp`
- `RenderCore/Public/RenderGraphBuilder.h`、`RenderCore/Public/RenderGraphDefinitions.h`、`Engine/Public/MeshBatch.h`、`Engine/Public/PrimitiveSceneProxy.h`
- `Engine/Public/MaterialShared.h`、`Engine/Public/Materials/MaterialInterface.h`、`Engine/Public/Materials/MaterialRenderProxy.h`、`Engine/Private/Materials/MaterialInstance.cpp`、`Engine/Private/Materials/MaterialRenderProxy.cpp`、`Engine/Private/Materials/HLSLMaterialTranslator.cpp`
- `Renderer/Private/ShadowDepthRendering.cpp`、`Renderer/Private/VelocityRendering.cpp`、`Renderer/Private/SceneVisibility.cpp`、`../../Shaders/Private/LocalVertexFactory.ush`、`../../Shaders/Private/Common.ush`

## Details の簡素化前後の検証

UE 5.8 の `VRM4U.Render.Fur`、`FurControls`、`FurDetails`、`FurSimulate`、`FurWind` で、旧係数の保持、プリセット、スライダーの往復、ゼロでの停止、Details の表示項目、Redraw 単体でのマテリアル設定、Simulate と風を確認しました。

シエンナとガルネラの各レベルを再保存せず、同じカメラと露出で 1920 × 1080 の画像を撮影しました。3 体の全身、Long の正面と背面は風と乱流を一時停止し、風ありの全身も撮影しました。各モデルで 3 体分の主要な既存係数と Fin の対象スロットは変更前後で一致しました。シエンナの Density は Short、Plush、Long の順に 1.4、1.1、0.78 で、標準プリセットの 6、4、3 には戻していません。

| 全画面の正規化 RMSE | シエンナ | ガルネラ |
| --- | ---: | ---: |
| 全身 | 0.230% | 0.234% |
| 正面の接写 | 0.556% | 0.503% |
| 背面の接写 | 0.234% | 0.572% |
| 全身、風あり | 1.056% | 1.480% |

毛の量、色、輪郭に目立つ変化はありませんでした。画像は完全一致しません。変更後の別起動間の差は無風の 3 視点で 0.070～0.241%、風ありで 0.965～1.534% です。同じ起動内で背面を撮り直しても、シエンナでは約 0.24%、ガルネラでは約 0.56% の差が出ます。風ありは揺れの位相を同期していません。両モデルで変更前から AssetList の参照先パッケージが存在しないという読み込み警告があります。

## シエンナの視線方向による法線補正

`/Game/FurSample/L_Sienna_Fur` の Long を位置 (143.1813, 34.7555, 90.1196)、Pitch 1°、Yaw −69.8°、水平 FOV 90° で確認しました。標準の描画経路と `-VrmFurExpanded` の両方で法線を確認しています。

見た目の比較では風と乱流を一時的に止め、同じ視点で静的スイッチだけを切り替えました。3072 × 1440 のバッファ一覧画像で World Normal のスカート上部 (2575, 90) から 240 × 120 画素を切り出し、RGB をガンマ 2.2 で線形化して −1～1 に戻し、各画素からカメラへ向かう方向との内積を求めました。内積が −0.25 未満の画素はオフで 187、オンで 0 です。この数は画像の縮小と量子化を含む目安です。通常の照明での見た目の差は小さく、リムライトの強度を 3.3 から 15 に上げると、赤い毛の上の明るい筋が弱まる様子を確認しやすくなります。白い模様や隙間の反射は残ります。照明や風の変更はレベルに保存していません。

負荷は風を含む通常のレベル設定で、UE 5.8、D3D12 SM6、RTX 4070 Ti、オフスクリーンのエディタビューポート 944 × 392、1/30 秒固定、モーションブラーなしで測定しました。各条件 3 回起動し、各回 20 回、16 フレーム間隔で ProfileGPU を取得しました。表は各 60 サンプルの中央値で単位は ms です。従来版だけが面法線の補正と転送を含みます。オフとオンは新しい実装の静的スイッチの値です。

| GPU 計測項目 | 従来版 | オフ | オン |
| --- | ---: | ---: | ---: |
| Graphics キュー全体 | 4.0990 | 4.1400 | 4.0945 |
| SceneRender | 3.9090 | 3.9365 | 3.9075 |
| VRM.Fur 合計 | 0.1870 | 0.1855 | 0.1875 |
| BasePass | 0.1665 | 0.1620 | 0.1630 |
| VelocityParallel | 0.1530 | 0.1530 | 0.1520 |
| ShadowDepths | 1.5005 | 1.5065 | 1.4925 |

Graphics キュー全体の平均は従来版 4.2343、オフ 4.2288、オン 4.2383 ms です。起動ごとのばらつきに対して差は小さく、全体の速度差は判断できません。VRM.Fur は 3 体分の生成処理の合計で、BasePass などはシーン全体です。

## ガルネラの旧面法線補正の比較（過去の計測）

`L_Galnera_Fur` の Short、Plush、Long 3 体を同時描画し、面法線の転送を追加する前と、補正強度 1・開始角度 80° の実装後を比較しました。UE 5.8.4、D3D12 SM6、RTX 4070 Ti、1280 × 720、1/30 秒固定です。各版で 3 回起動し、各回フレーム 120～344 を 16 フレーム間隔で ProfileGPU に記録しました。以下は各 45 サンプルの中央値です。

| GPU 処理 | 変更前 (ms) | 補正後 (ms) |
| --- | ---: | ---: |
| FinGenerate | 0.767 | 0.763 |
| VRM.Fur | 0.786 | 0.783 |
| BasePass | 0.905 | 1.044 |
| VelocityParallel | 0.880 | 0.893 |
| ShadowDepths | 1.628 | 1.644 |
| グラフィックスキュー全体 | 7.223 | 7.122 |

FinGenerate は VRM.Fur に含まれます。BasePass 以下はシーン全体です。BasePass の増加は 0.139 ms で、同じ設定の別起動でも再現しました。キュー全体の平均値は 7.140 → 7.221 ms で、全体の中央値とは増減が逆です。この計測では全体の短縮は確認できません。

カメラを固定した比較では、袖を下から見たときに毛の縁の陰影が変化しました。通常の構図では違いは小さく、尻尾の大きな変化は見られませんでした。ワールド法線表示では同じマテリアルで強度 0 と 1 を比較しました。毛の根元付近に見える板状の輪郭や隙間は、法線の補正では解消しません。

## ガルネラの Velocity 最適化（法線補正前）

下毛の根元と先端、上毛の各分割点の中心、補正後の半幅、法線を Compute Shader で一度求め、左右の頂点で共有します。毛束ごとの横方向と分割点の中心・半幅だけを 2 フレーム分保持します。法線と毛流れは当該フレームのみです。Vertex Factory は不変の分割点アドレスを両フレームで共有し、前回の位置復元には 2 個の float4 を読みます。リセット時は前回と現在が同じ領域を参照します。FP32、毛束数、分割数、風、バネ、影、SSSProfile は従来通りです。

`L_Galnera_Fur` のコートと尻尾、Short / Plush / Long の 3 体を同時に描画しました。UE 5.8.4、D3D12 SM6、RTX 4070 Ti、1280 × 720、1/30 秒固定です。各版で 3 回起動し、各回フレーム 120～344 を 16 フレーム間隔で 15 回ずつ ProfileGPU に記録しました。下表は各 45 サンプルの中央値（ms）です。比較元は既に専用 Vertex Factory を利用していた版です。

| GPU 処理 | 変更前 | 変更後 |
| --- | ---: | ---: |
| VelocityParallel | 1.029 | 0.882 |
| FinGenerate | 0.674 | 0.770 |
| VRM.Fur | 0.692 | 0.788 |
| BasePass | 0.856 | 0.905 |
| ShadowDepths | 1.749 | 1.641 |
| グラフィックスキュー全体 | 7.304 | 7.392 |

VelocityParallel、BasePass、ShadowDepths はシーン全体です。FinGenerate は VRM.Fur に含まれます。Velocity が約 14.3% 軽くなった一方で、分割点ごとの出力が増え、生成と BasePass は重くなりました。全体の平均は 7.380 → 7.292 ms、中央値は 7.304 → 7.392 ms で、全体の短縮は確認できませんでした。

計測区間外のフレーム 95、365、397、420、457、480 で通常画像とポストプロセス直前の SceneVelocity（PF_A16B16G16R16）を記録しました。変更前と変更後の通常画像の正規化 RMSE は 0.156～0.186%、変更前を撮り直した場合は 0.155～0.184% です。Velocity は SM6 のガンマ符号化を復号し、XY を画面ピクセル単位で比較しました。双方の有効画素でのフレーム別 RMS 誤差は最大 0.00175 px、単一画素の最大差は 0.701 px 未満でした。0.1 px を超えたのは全 6 フレームで延べ 15 画素で、別に速度の有無が切り替わった画素が延べ 3 個あります。完全なビット一致はありません。

## ガルネラの描画負荷（SSSProfile 適用後、Velocity 最適化前）

`L_Galnera_Fur` の Short、Plush、Long 3 体のコートと尻尾を同時に描画しました。方向風と左右移動を有効にし、カメラと時間刻み（1/30 秒）を揃えています。UE 5.8.4、D3D12 SM6、RTX 4070 Ti、1280 × 720 のオフスクリーン描画です。上毛 582,571 束、下毛 873,857 束で、3 体合計 6,838,684 頂点、3,925,828 三角形のままです。地肌と毛の SSSProfile、毛のマスク、影、揺れの設定は共通です。

初期化後のフレーム 120～344 を 16 フレーム間隔で ProfileGPU に記録しました。変更前と最適化後は各 15 回 × 2 起動の中央値、比較用の通常頂点出力は 15 回 × 1 起動の中央値です。単位は ms です。

| 項目 | 変更前 | 最適化後（既定） | 通常頂点出力での最適化 |
| --- | ---: | ---: | ---: |
| FinGenerate 合計 | 2.840 | 0.678 | 2.524 |
| VRM.Fur 全体 | 2.849 | 0.697 | 2.538 |
| BasePass | 1.413 | 0.872 | 1.415 |
| ShadowDepths | 2.006 | 1.727 | 2.049 |
| VelocityParallel | 0.910 | 1.023 | 0.912 |
| グラフィックスキュー全体 | 9.978 | 7.141 | 9.540 |

FinGenerate は VRM.Fur の内訳です。BasePass 以下はシーン全体の値で、各行の中央値は独立に算出しています。速度描画では前フレームの形状も展開するため負荷が増えます。初回の毛根生成やシェーダーコンパイル、CPU 時間、GPU 読み戻しは測定に含めていません。

- 初回に毛根の三角形、重心座標、UV、乱数を保存します。動的な処理では毛束ごとの共通計算をまとめ、バネの履歴を FP32 のまま 1 束 64 バイトから 48 バイトに減らしました。
- 専用の Vertex Factory は現在と前回の毛束状態を参照します。毎フレームの形状出力はバネ履歴とヘッダーを除き、従来の 1 頂点 76 バイトから 1 束 80 バイトになりました。通常の頂点出力と展開式を共有しています。対応しないマテリアル等では通常出力に戻り、起動引数 `-VrmFurExpanded` でも通常出力を指定できます。
- 非表示セクションの生成を省き、影が必要な場合は画面外でも生成します。再開時に古いバネ履歴をリセットします。コートを隠し、次に尻尾を隠して逆順で戻すと、FinGenerate の回数は 12 → 6 → 0 → 6 → 12 と変化しました。
- 6 フレーム（95、365、397、420、457、480）の全画面の正規化 RMSE は変更前と最適化後で 0.156～0.188%、変更前を再撮影した場合は 0.157～0.184% でした。完全な画素一致はありません。別途 GPU から読み戻した 1,165 件では、曲げ量 X はログの精度で一致し、曲げ速度 X の差は最大 0.00001 でした。

## M0 実測メモ（毛への SSSProfile 適用前）

UE 5.8.4 / D3D12 SM6 / RTX 4070 Ti、1280 × 720 のオフスクリーン描画で ProfileGPU を採取しました。毛への SSSProfile 適用前、Root Spread 0.8、Undercoat 有効、下毛の倍率 1.5 での各レベルの 1 フレーム中の FinGenerate の合計です。描画・影・初回分布作成・他のゲーム処理は含みません。

| レベル | 対象 | 生成パス |
| --- | --- | ---: |
| L_FurComparison | 4 体中 2 体に Fin | 0.638 ms |
| L_Sienna_Fur | 3 体のスカート・ブーツ | 0.847 ms |
| L_Galnera_Fur | 3 体のコート・尻尾 | 2.829 ms |

下毛追加前のバネ検証では、ガルネラのプレビューで風・重力を切り、移動後のバネ応答を GPU から読み戻しました。Long のコートの先頭の束では、親の移動停止後、横方向の曲げ量が 0.171、0.073、−0.008、−0.004 とゼロに近づきました。値は長さで正規化した曲げ方向ベクトルの X 成分です。

方向風の検証ではガルネラの移動を一時停止し、同じ風源を +X、−X、風速ゼロに切り替えました。Long の先頭の毛束の曲げ量 X はコートで +0.323、−0.274、+0.048、尻尾で +0.053、−0.076、+0.004 でした。各条件の 1 フレームの値で、重力は有効です。移動再開後も風と慣性を合成して描画しました。通常のサンプルでは風向は固定です。

## 確認した UE 5.8 ソース

`Engine/Source/Runtime` からの相対パスです。

- Fur の Details と数値の編集 — `../Editor/PropertyEditor/Public/PropertyEditorModule.h`、`../Editor/PropertyEditor/Public/IDetailCustomization.h`、`../Editor/PropertyEditor/Public/DetailLayoutBuilder.h`、`../Editor/PropertyEditor/Public/DetailCategoryBuilder.h`、`../Editor/PropertyEditor/Public/IDetailsView.h`、`../Editor/PropertyEditor/Public/PropertyPath.h`、`../Editor/PropertyEditor/Private/DetailLayoutBuilderImpl.cpp`、`Engine/Classes/Components/ActorComponent.h`、`Engine/Private/Components/ActorComponent.cpp`、`CoreUObject/Public/UObject/UnrealType.h`、`CoreUObject/Private/UObject/Obj.cpp`、`Core/Public/GenericPlatform/GenericPlatformMath.h`
- 視線補正と計測 — `Engine/Public/Materials/MaterialExpressionStaticSwitchParameter.h`、`Engine/Public/Materials/MaterialExpressionStaticBoolParameter.h`、`../Editor/MaterialEditor/Private/MaterialEditingLibrary.cpp`、`../Editor/UnrealEd/Public/Subsystems/UnrealEditorSubsystem.h`、`../Developer/FunctionalTesting/Public/AutomationBlueprintFunctionLibrary.h`、`RHI/Private/GPUProfiler.cpp`
- 毛の法線とマテリアル — `../../Shaders/Private/LocalVertexFactory.ush`、`../../Shaders/Private/MaterialTemplate.ush`、`Engine/Private/LocalVertexFactory.cpp`、`Engine/Public/Materials/Material.h`、`Engine/Public/Materials/MaterialFunction.h`、`Engine/Public/Materials/MaterialExpressionScalarParameter.h`、`Engine/Private/Materials/MaterialExpressions.cpp`、`Engine/Private/Materials/MaterialInstance.cpp`、`../Editor/MaterialEditor/Public/MaterialEditingLibrary.h`、`../Developer/AssetTools/Public/IAssetTools.h`、`Engine/Private/GameViewportClient.cpp`、`Engine/Private/ShowFlags.cpp`
- Simulate の複製と復帰 — `CoreUObject/Private/Serialization/DuplicateDataWriter.cpp`、`Engine/Classes/Components/MeshComponent.h`、`Engine/Private/Components/MeshComponent.cpp`、`../Editor/UnrealEd/Public/Editor.h`、`../Editor/UnrealEd/Private/PlayLevel.cpp`、`../Editor/UnrealEd/Public/Tests/AutomationEditorCommon.h`、`../Editor/UnrealEd/Private/Tests/AutomationEditorCommon.cpp`
- Details の更新と検証 — `Engine/Private/Components/ActorComponent.cpp`、`Engine/Classes/Components/ActorComponent.h`、`CoreUObject/Private/UObject/Obj.cpp`、`CoreUObject/Public/UObject/UnrealType.h`、`../Editor/PropertyEditor/Private/MaterialList.cpp`、`../Editor/PropertyEditor/Public/IDetailsView.h`、`../Editor/PropertyEditor/Private/SDetailsViewBase.cpp`、`Slate/Private/Widgets/Views/STableViewBase.cpp`
- 速度の出力と読み戻し — `../../Shaders/Private/VelocityShader.usf`、`../../Shaders/Private/Common.ush`、`Renderer/Private/VelocityRendering.cpp`、`Renderer/Private/SceneTextures.cpp`、`Renderer/Internal/PostProcess/PostProcessInputs.h`、`Engine/Public/SceneTexturesConfig.h`、`RHI/Public/RHIGPUReadback.h`、`Core/Public/PixelFormat.h`

- 毛束の頂点展開とシェーダー切り替え — `Engine/Public/MaterialShared.h`、`Renderer/Public/MeshMaterialShader.h`、`RenderCore/Public/VertexFactory.h`、`RenderCore/Public/ShaderPermutation.h`、`RenderCore/Public/RenderGraphUtils.h`、`../../Shaders/Private/LocalVertexFactory.ush`、`../../Shaders/Private/BasePassVertexShader.usf`、`../../Shaders/Private/ShadowDepthVertexShader.usf`
- 非表示判定 — `Engine/Public/PrimitiveSceneProxy.h`、`Engine/Private/PrimitiveSceneProxy.cpp`、`Engine/Public/SceneView.h`、`Engine/Public/ConvexVolume.h`、`Engine/Private/Components/SkinnedMeshComponent.cpp`
- SSSProfile の継承と法線 — `Engine/Public/Materials/MaterialInterface.h`、`Engine/Public/Materials/MaterialInstance.h`、`Engine/Private/Materials/MaterialInstance.cpp`、`Engine/Private/Materials/MaterialInterface.cpp`、`Engine/Private/Materials/MaterialInstanceDynamic.cpp`、`Engine/Public/SkinnedMeshComponentHelper.h`、`Engine/Classes/Engine/EngineTypes.h`、`Engine/Classes/Engine/SubsurfaceProfile.h`、`../../Shaders/Private/MaterialTemplate.ush`、`../Editor/MaterialEditor/Public/MaterialEditingLibrary.h`
- 方向風の取得と更新 — `Engine/Public/SceneInterface.h`、`Engine/Public/SceneProxies/WindSourceSceneProxy.h`、`Engine/Private/WindDirectionalSource.cpp`、`Engine/Classes/Components/WindDirectionalSourceComponent.h`、`Engine/Classes/Engine/WindDirectionalSource.h`、`Renderer/Private/RendererScene.cpp`
- GPU 変形結果の取得条件とバッファ形式 — `Engine/Public/SkeletalRenderPublic.h`、`Engine/Public/CachedGeometry.h`、`Engine/Private/SkeletalRenderGPUSkin.cpp`、`Engine/Private/GPUSkinCache.cpp`、`Engine/Public/SkeletalMeshDeformerHelpers.h`、`Engine/Private/SkeletalMeshDeformerHelpers.cpp`
- 描画タイミングと頂点入力 — `Engine/Public/SceneViewExtension.h`、`Renderer/Private/SceneRendering.cpp`、`Renderer/Private/RendererScene.cpp`、`Engine/Public/LocalVertexFactory.h`、`Engine/Private/LocalVertexFactory.cpp`、`RenderCore/Public/RenderGraphBuilder.h`、`RenderCore/Public/RenderGraphResources.h`
- マテリアルとプレビュー — `Engine/Public/Materials/MaterialInstanceDynamic.h`、`Engine/Private/Materials/MaterialExpressions.cpp`、`Engine/Classes/Components/SkinnedMeshComponent.h`、`Engine/Classes/Components/MeshComponent.h`

# VrmMeshShadowCaptureComponent の使い方

UE 5.4 以降の Windows / D3D12 / SM6 を対象とします。ライトや追加のメッシュ、SceneCapture2D は不要です。Vrm Scene Capture のシャドウアトラスは UE 5.8 以降が対象です。

## 前髪から顔に影を落とす

1. Blueprint で、描画対象のメッシュの子孫に Vrm Mesh Shadow Capture を配置します。間に Scene Component を複数挟めます。アタッチ階層を上にたどり、最初に見つかった Skeletal Mesh、Poseable Mesh または Vrm Poseable Mesh を描画します。対象がなければ深度と投影情報をクリアします。
2. メッシュの直下にあるコンポーネントの親ソケットに頭ボーンを指定します。投影の位置と向きは Vrm Mesh Shadow Capture 自身で決まり、ローカル +X が投影方向です。前髪の斜め上から顔に向けて調整します。幅は Ortho Width、奥行きは Near Plane と Far Plane で指定します。単位は cm です。コンポーネントの Scale は投影サイズに使いません。
3. Material Slots に前髪の**スロット名**を指定します。空配列はすべてのスロット、存在しない名前だけの配列は描画なしです。前髪と後ろ髪が同じスロットの場合は同時に描画されます。
4. 顔のマテリアルに Texture Object Parameter を2個作り、ShadowDepth と ShadowProjectionData と名付けます。両方を Custom ノードの同名入力につなぎ、Absolute World Position の XYZ を WorldPosition に直接つなぎ、PixelNormalWS を NormalWS につなぎます。Scalar Parameter を4個作り、`BiasCm` に 0.2 cm、`MaxShadowDistance` に 5 cm、`ShadowFadeDistance` に 2 cm、`ViewFadeStrength` に 0.8 を設定して同名の入力につなぎます。
5. Custom ノードの Include File Paths に `/VRM4UShaders/Private/VrmShadowAtlas.ush` を追加し、出力を Float 1 にします。
6. BeginPlay で顔の Dynamic Material Instance を作り、コンポーネントの Apply To Material に渡します。複数の顔マテリアルにはそれぞれ設定します。RT の参照先を切り替えたときは再設定します。

```hlsl
return VrmSampleMeshShadowMap(ShadowDepth, ShadowProjectionData, WSToDF(LWCWorldPosition), NormalWS, BiasCm, true, 0, MaxShadowDistance, ShadowFadeDistance, Parameters.CameraVector, ViewFadeStrength);
```

### 光方向への追従を切り替える

UE 5.6〜5.9 で [Vrm Light Direction](LightDirection.md) の子にすると、**Use GPU Light Direction**（既定オン）が使えます。オンでは親の **Light Source** が **Direct Lights**（既定）ならその描画で求めた直接光の方向を、**TLV** なら前回の光方向を使います。照明の変化に即座に追従させる場合は **Direct Lights** と **Rotation Speed = 0** を選びます。オフではキャプチャ自身の Transform で描きます。どちらでもマテリアルと Custom ノードは共通です。カメラカット時は最初の測定結果を補間なしで反映します。

ボーン相対の角度制限と反転時のフェードは、親の **Vrm Light Direction → Relative Limits** で設定します。**Limit Relative Light Direction** をオンにして **Clamp and Fade** を選ぶと、背面で左右が切り替わるときに影が消えます。

照明の向きが急に変わるときの影の濃さは、親の **Vrm Light Direction → MeshShadow Turn Fade** で設定します。既定では秒速 180° から薄くなり、秒速 720° 以上で通常の 25% の濃さになります。**Turn Fade Strength** を 0 にすると無効です。光が相殺されている間の影の濃さは **MeshShadow Cancellation Fade** で調整します。向きが止まっても相殺による減衰は残ります。保持を解除する割合は **Stabilization → Hold Release Threshold** で変更できます。[調整項目と相殺時の動作](LightDirection.md) を参照してください。既存の Custom ノードもシェーダーの再コンパイルで反映されます。

### 近くの面だけに影を落とす

距離は、深度マップに記録された一番手前の面から影を受ける位置まで、投影方向に沿って測ります。前髪だけを対象にするときは Material Slots で前髪を選んでください。キャプチャの Near Plane と Far Plane の範囲内で有効です。

上の設定では正面を向いた受け面の影は 3 cm まで元の濃さで、4 cm で半分、5 cm 以上で消えます。PCF は各サンプルの影を距離に応じて線形に弱めてから平均します。背面は距離にかかわらず影なしです。テクスチャの追加やキャプチャの変更は不要です。

### 後ろから見たときに影を薄くする

`ViewFadeStrength` が 0.8 の場合、正面から見た影の濃さを 100% とすると、真横で 80%、真後ろで 20% になります。距離による濃さと掛け合わせるため、上の例で 4 cm 離れた面を真後ろから見ると、元の濃さの 10% になります。投影元に背を向けた面は引き続き影なしです。

MeshShadow のローカル +X がキャラの前から後ろへ向くようにします。親の +X がキャラの正面なら、相対回転の Yaw を 180°、Roll を 0° にして、Pitch で投影角度を調整します。真下に投影する場合も Yaw を合わせてください。正面はワールドの上方向と投影の右方向（ローカル +Y）の外積から求めるため、頭にアタッチすると頭の回転にも追従します。

投影行列の読み取りを再利用し、`Parameters.CameraVector` と正面を水平面で比較します。カメラ用の入力ピンや Blueprint の更新は不要です。水平成分がゼロの場合は視点フェードを適用しません。

従来の7引数の呼び出しは距離・視点フェードなし、9引数は距離フェードのみです。距離フェード対応済みの Custom ノードには `ViewFadeStrength` の入力を1つ追加し、上のコードに差し替えます。

### 影の取得元に合わせた関数の選択

| 取得元 | Custom ノードで使う関数 |
| --- | --- |
| Vrm Mesh Shadow Capture のみ | `VrmSampleMeshShadowMap` |
| 通常ライト、VSM、または取得元を切り替える場合 | `VrmSampleShadowMap` |
| 画面空間の RT_ShadowMask | `VrmSampleShadowMask` |

Vrm Scene Capture 2D のライト用アトラスでは、同じキャプチャの `RT_ShadowDepth` と `ShadowProjectionData` を受け側の `ShadowDepth` と `ShadowProjectionData` に設定します。距離と視点のフェードは Mesh Shadow 専用です。

```hlsl
return VrmSampleShadowMap(ShadowDepth, ShadowProjectionData, WSToDF(LWCWorldPosition), NormalWS, BiasCm, true, 0);
```

`VrmSampleMeshShadowMap` は1枚全体を使う平行投影専用です。背面では投影行列の3行を読んで終了します。正面では投影情報を計6か所読みます。`VrmSampleShadowMap` は通常シャドウと VSM のカスケード、スポットライト、キューブ面に対応します。投影行列から各位置のライト方向を求めます。カメラ方向はカスケードの選択に使います。

### 位置精度と影の輪郭

- 入力ピン名は `WorldPosition` です。UE が生成する高精度側の変数 `LWCWorldPosition` を `WSToDF` に渡します。手前で float3 に変換すると精度が失われます。投影原点の High / Low を引いてから相対座標を float3 にします。
- 受け面の法線と投影元へ向かう方向のなす角が約75度から90度の間で、影の強さを滑らかに下げます。真横・背面では影が消えます。法線マップを反映するため、影の結果をマテリアルの Normal 入力に戻さないでください。
- 品質1は1点比較です。Tent PCF の範囲は品質2で 2×2、品質3で 4×4、品質4以上で 6×6 です。中心に近いほど比較結果を強く反映し、タイル外と未割当サンプルは重みから除きます。品質2は従来のバイリニアと同じ重みです。
- PCF 時は位置の画面微分で求めた受け面の傾きから、各テクセルの中心に合わせて比較深度を補正します。補正量には上限を設け、面を求められないときは BiasCm のみを使います。背面フェードには PixelNormalWS を使います。
- `RT_ShadowMask` の Captured Atlas チャンネルでは、カメラ相対座標とシーン深度から復元した面の法線を使います。独立したネイティブライトのマスク処理は対象外です。追加の RT は不要で、投影情報は従来の 10×64 RGBA32f です。

結果は明部が 1、影が 0 です。影の強さは `1 - Visibility` に顔側のマスクや強度を掛けて調整します。範囲外と無効な投影は明部になります。

| 引数 | 内容 |
| --- | --- |
| ShadowDepth, ShadowProjectionData | 同じコンポーネントの深度と投影情報の2枚 |
| WorldPosition | Absolute World Position の XYZ を直接接続。コード内では `WSToDF(LWCWorldPosition)` を使用 |
| NormalWS | 影を受ける面のワールド空間の法線（PixelNormalWS）。両関数とも必須 |
| BiasCm | 深度比較のバイアス。単位は cm。例では 0.2 |
| usePCF | true でフィルタ有効、false で1点比較 |
| qualityOverride | 0 で出力側の品質を使用。1 は1点、2～4 はフィルタ範囲を拡大 |
| MaxShadowDistance | MeshShadow の最大距離（cm）。省略または 0 以下で距離制限なし |
| ShadowFadeDistance | 最大距離の手前で影を薄くする幅（cm）。省略または 0 以下で即座に切り替え。最大距離を超える幅は最大距離に制限 |
| ToCamera | 受け面からカメラへ向かうベクトル。Custom ノード内で `Parameters.CameraVector` を渡す |
| ViewFadeStrength | 真後ろで影を弱める割合。0 で無効、1 で完全に消える |

画面空間の RT_ShadowMask だけは別関数です。Custom ノードの出力を Float 3 にし、Texture Object と ScreenPosition の ViewportUV を渡します。

```hlsl
return VrmSampleShadowMask(ShadowMask, ViewportUV);
```

## 影を描くマテリアル

| Material Mode | 描画方法 |
| --- | --- |
| Use Mesh Materials（既定） | 親メッシュの各スロットに現在適用されているマテリアルを使用。MID などで上書きした場合はそちらを優先 |
| Use Shadow Material、Shadow Material 未指定 | 軽量な組み込み描画。Use Opacity Mask が有効なら UV0 で mtoon_tex_MainTex のアルファを比較。パラメータ名は変更可能。テクスチャがない場合は全面を描画 |
| Use Shadow Material、Shadow Material 指定 | 選択された全セクションに同じ影用の Surface マテリアルを適用 |

Surface マテリアルは Used with Skeletal Mesh を有効にしてください。マテリアル経路では WPO とマスクを評価し、Masked にはマテリアル自身のクリップ値、Translucent には Mask Threshold を使います。半透明の影は二値です。色合成や SceneColor などのシーンテクスチャに依存する処理は再現しません。特殊半透明の見た目と落ち影を独立させる場合は Use Shadow Material が適しています。出力先の RT を影を描く側の WPO やマスク計算に使わないでください。

## 出力と更新

- 1コンポーネントにつき ShadowDepth（既定 1024×1024、R32f、手前ほど大きい正規化深度）と ShadowProjectionData（10×64、RGBA32f）を自動生成します。手動で RT を指定すると指定サイズ・形式に初期化します。別の出力や別キャラと同じ RT を共有しないでください。
- Capture Every Frame と Update When Not Rendered は通常描画・MRQ ともに常時オンです。親メッシュの描画履歴にかかわらず、毎フレーム最初の対応ビューの BasePass 前に更新します。親自身のアニメーションやスキニング更新は強制しません。
- 同じフレーム内の複数ビューでは結果を共有します。対象メッシュが変わったときや Capture Shadow を呼んだときは同じフレーム内でも再取得します。影の出力を止めるには Enabled をオフにします。
- Draw Frustum は投影範囲と方向、Preview Shadow Depth はゲーム画面の左上に深度を表示します。GPU 追従時は親の Skip CPU Rotation をオンにしても、Draw Frustum は読み戻した光方向で投影範囲を表示します。実際の影より数フレーム遅れることがあります。
- GPU Skin Cache、Mesh Deformer、インライン GPU スキニングに対応します。UE が親メッシュに選んだ描画経路を使います。Skin Cache なしで使う場合は、プロジェクトでインライン GPU スキニング用シェーダーのコンパイルを有効にしてください。CPU スキニングと Nanite メッシュは対象外です。
- UE 5.5 の Skin Cache は同じフレーム内で変更したボーンの位置を次の描画に反映しないことがあります。Capture Shadow は親の Skin Cache を強制更新しません。
- MeshShadow 単体の検証は描画可能な UE エディタで `Automation RunTests VRM4U.Render.MeshShadowCapture` を実行します。

### 複数のキャプチャと負荷

前髪と後ろ髪など、同じメッシュの部位を別々に投影するときは、部位ごとにコンポーネントを配置できます。各コンポーネントで Material Slots と投影範囲を指定してください。

- 同じ親メッシュに対する描画要求が同じ BasePass 前にそろうと、親の描画オブジェクトと LOD の取得は1回です。描画と出力 RT は個別です。インラインスキニングでは投影ごとに選択セクションのスキニング処理が発生します。
- スロットの選択結果と LOD ごとの対応表を再利用します。アセット、スロット指定、選択に使う名前、LOD の対応表が変わると作り直します。現在のマテリアルとマスクテクスチャはキャプチャごとに取得します。
- 黒をクリア色とする RT は描画開始時にクリアします。クリア色が違う RT や描画対象がない場合は、個別に黒でクリアします。
- MeshShadow の受け側では平行投影の直交する3軸から深度勾配を計算します。既定の品質2では1回の GatherRed で4点を比較し、端ではテクスチャ外の点を除外します。品質3・4の Tent PCF はアトラスと共通です。
- コンポーネントの Tick は Draw Frustum を使うときだけ有効になります。キャプチャ自体は描画のタイミングに合わせて更新します。

## 実装箇所

- `Source/VRM4URender/Public/VrmMeshShadowCaptureComponent.h` と `Private/VrmMeshShadowCaptureComponent.cpp` がアタッチ親の解決、投影設定、出力の所有とビューごとの更新を担当します。
- `Source/VRM4URender/Private/VrmMeshShadowCaptureRenderer.h` と `VrmMeshShadowCaptureRenderer.cpp` が現在の LOD から対象セクションを選び、親の VertexFactory で影用に再描画します。
- `Shaders/Private/VrmMeshShadowCapture.usf` が組み込み用、`VrmMeshShadowCaptureMaterial.usf` が親または指定マテリアル用です。
- `Source/VRM4URender/Private/VrmShadowAtlas.h` と `VrmShadowAtlas.cpp` に投影情報の共通出力処理があります。ローカル影は投影種別 6、タイル数 1 です。
- `Shaders/Private/VrmShadowAtlas.ush` が参照関数、`VrmShadowMask.usf` が画面空間のマスク計算です。
- `Source/VRM4URender/Private/VrmMeshShadowCaptureTest.cpp` と `VrmShadowAtlasTest.cpp` が自動テストです。

### UE 5.4 以降の互換処理

UE 5.4 では親の `USkinnedMeshComponent` から描画要求ごとに MeshObject とシーンプロキシを取得し、描画時にプロキシが一致する場合だけ使用します。Skin Cache や Mesh Deformer の頂点ストリームは `GetVertexFactoryUserData` を通してセクションごとに渡します。組み込み用シェーダーはメッシュのローカル座標を使い、通常の GPU スキニングでは頂点 ID を明示的に受け取ります。

UE 5.5～5.7 は `FSkeletalMeshSceneProxy::GetMeshObject`、5.8 以降は `FSkeletalMeshDeformerHelpers::GetSkeletalMeshObject` で親を取得します。

全モードで `GetSkinVertexFactory` を使ってセクション単位の `FMeshBatch` を作ります。親が変形済みの頂点バッファを使っていれば UE が再利用し、インラインスキニングなら影用の頂点シェーダーでスキニングします。組み込み描画は UV0 を静的頂点バッファから取得します。

描画データが未準備の場合は深度と投影情報をクリアし、次に描画できるビューで再試行します。通常は次のフレームです。再試行フラグが立った場合は同一フレーム内の別ビューでも更新します。

互換処理では `Engine/Source/Runtime/Engine/` 以下の `Public/SkeletalMeshSceneProxy.h`、`Public/SkeletalRenderPublic.h`、`Private/SkeletalRenderGPUSkin.cpp`、`Private/SkeletalMeshDeformerHelpers.cpp`、`Public/SceneViewExtension.h`、`Public/MaterialShared.h`、`Public/Materials/Material.h` のほか、`Engine/Shaders/Private/GpuSkinVertexFactory.ush` と `LocalVertexFactory.ush` を参照しています。

UE 5.4 の頂点ストリームと描画パスについては `Engine/Source/Runtime/` 以下の `Engine/Classes/Components/SkinnedMeshComponent.h`、`Engine/Private/SkeletalMesh.cpp`、`Engine/Private/LocalVertexFactory.cpp`、`Renderer/Public/MeshDrawShaderBindings.h`、`Renderer/Public/MeshPassProcessor.inl` も参照しています。

### 参照した UE 5.8 ソース

LWC と法線入力については `Engine/Shaders/Private/WorldSpaceMath.ush`、`DoubleFloat.ush`、`DoubleFloatOperations.ush` と、`Engine/Source/Runtime/Engine/Private/Materials/MaterialExpressionsToMIR.cpp`、`MaterialIRToHLSLTranslator.cpp`、`HLSLMaterialTranslator.cpp`、`Engine/Source/Runtime/Engine/Public/Materials/MaterialExpressionWorldPosition.h` を確認しました。スポットライトのテストでは `Engine/Source/Runtime/Engine/Private/SpotLight.cpp` と `Engine/Source/Runtime/Engine/Classes/GameFramework/Actor.h` を確認しました。

以下は `Engine/Source/Runtime/` からの相対パスです。

- `Engine/Private/Components/SkinnedMeshComponent.cpp`、`Engine/Classes/Engine/SkinnedAsset.h`、`Engine/Classes/Engine/SkinnedAssetCommon.h`、`Engine/Private/SkinnedAsset.cpp`
- `Engine/Public/PrimitiveComponentId.h`、`Engine/Public/Rendering/MultiSizeIndexContainer.h`、`Engine/Classes/Components/MeshComponent.h`、`Engine/Classes/Components/ActorComponent.h`、`Engine/Private/Components/ActorComponent.cpp`、`Engine/Classes/Engine/EngineBaseTypes.h`
- `RenderCore/Private/RenderGraphUtils.cpp`、`RenderCore/Public/RenderResource.h`、`RHI/Public/RHIResources.h`、`RHI/Public/RHIDefinitions.h`、`RHI/Private/RHI.cpp`
- `Core/Public/Containers/ContainerAllocationPolicies.h`、`Core/Public/Templates/Atomic.h`

- `Engine/Classes/Components/SkinnedMeshComponent.h`、`Engine/Classes/Components/SceneComponent.h`、`Engine/Private/Components/PoseableMeshComponent.cpp`
- `Engine/Public/SkeletalMeshDeformerHelpers.h`、`Engine/Private/SkeletalMeshDeformerHelpers.cpp`、`Engine/Public/CachedGeometry.h`、`Engine/Public/SkeletalRenderPublic.h`
- `Engine/Private/SkeletalRenderGPUSkin.cpp`、`Engine/Private/GPUSkinCache.cpp`、`Engine/Private/SkeletalMeshSceneProxy.cpp`、`Engine/Private/LocalVertexFactory.cpp`
- `Engine/Public/SceneViewExtension.h`、`Renderer/Private/SceneRenderBuilder.cpp`、`Renderer/Private/DeferredShadingRenderer.cpp`
- `Renderer/Public/MeshMaterialShader.h`、`Renderer/Public/MeshPassProcessor.inl`、`Renderer/Private/ShadowDepthRendering.cpp`、`Engine/Private/Materials/MaterialShared.cpp`
- `RenderCore/Public/RenderGraphBuilder.h`、`Engine/Classes/Engine/TextureRenderTarget2D.h`、`Engine/Public/Materials/MaterialInstanceDynamic.h`

描画とマテリアルの参考にしたファイルは `Engine/Shaders/Private/DepthOnlyPixelShader.usf`、`Engine/Shaders/Private/MaterialTemplate.ush`、`Engine/Plugins/Runtime/nDisplay/Shaders/Private/UVLightCardShaders.usf`、`Engine/Plugins/Runtime/HairStrands/Source/HairStrandsCore/Private/GroomManager.cpp` です。

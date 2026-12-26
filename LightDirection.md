# Vrm Light Direction

UE 5.6〜5.9 用の Scene Component です。コンポーネントの位置で複数の光の寄与を合成し、ローカル +X を光が進む方向に向けます。Directional Light と Lumen は不要です。最も強いライトの Actor を特定する機能はありません。

## 頭の影を首や肩に落とす

```text
Skeletal Mesh
└─ Vrm Light Direction       Head ボーンにアタッチ
   └─ Vrm Mesh Shadow Capture
```

1. Blueprint で **Vrm Light Direction** を追加し、Skeletal Mesh の Head ボーンまたはソケットに取り付けます。位置を頭の中心に合わせ、回転は既定の Absolute のままにします。親の位置に追従し、向きはワールド空間の光に合わせます。
2. 既存の **Vrm Mesh Shadow Capture** をその子にして、相対回転をゼロにします。Near Plane が 0 cm、Far Plane が 60 cm、スケールが 1 の場合は相対位置を **(-30, 0, 0) cm** にします。投影範囲の中心が頭に残ります。一般には相対 X を `-(Near Plane + Far Plane) / 2` にします。
3. **Draw Debug** で矢印を確認します。緑は有効な方向を取得した状態、オレンジはフォールバックです。矢印は補正・補間後の +X を示します。必要に応じて MeshShadow の Ortho Width と深度範囲を調整します。

[MeshShadow の設定とマテリアル](MeshShadowCapture.md) はそのまま使えます。別の子コンポーネントを取り付けても同じ向きに追従します。

## 設定と Blueprint 出力

| 設定 | 初期値 | 動作 |
|---|---|---|
| Sky Light Weight | 1 | Sky Light の方向成分に掛ける倍率。0 で TLV だけを使用 |
| Rotation Speed | 10 | 毎秒の追従率。0 で取得済みの方向に即時回転。初めて有効な方向を受け取ったときは補間を省略 |
| Min Elevation | −90° | 光源の最低仰角。初期状態では制限なし。15° にすると水平光でも影を下向きに投影 |
| Rotation Offset | (0, 0, 0) | 仰角調整後、またはフォールバック時に加えるローカル回転 |
| Fallback Rotation | Pitch −45°、Yaw 0°、Roll 0° | 初回、消灯時、方向が相殺されたとき、範囲外などに使うワールド回転 |
| Draw Debug | オフ | 光の進行方向を矢印で表示 |

- **Has Light Direction** は十分な方向成分を取得できたかを返します。
- **Light Direction** は補正前の光の進行方向をワールド空間の単位ベクトルで返します。光源側を知りたい場合は符号を反転します。無効時はゼロです。
- **Light Strength** は方向成分の大きさを表す相対値です。均一な光や逆方向の光が相殺されると、明るい場所でも小さくなります。
- 補正と補間を含む実際の投影方向は **Get Forward Vector** で取得します。

## 描画条件と制限

- デスクトップの単一メインビューを対象とします。SceneCapture・反射キャプチャを測定元に使いません。計測用のシーン再描画は行いません。
- 既存の Translucency Lighting Volume（TLV）をぼかし前に参照します。ライトの **Affect Translucent Lighting** がオフの場合、そのライトは TLV に寄与しません。TLV を無効にしている、または利用できない場合はフォールバックします。CVar は変更しません。
- 結果は照明の近似です。小さな遮蔽物、細いスポット、逆方向からの光、カメラからの距離や位置で、キャラクター表面の実際の受光とずれることがあります。
- 対象をビューごとにまとめて Compute Shader で測定し、非同期で読み戻します。GPU の混雑やフレーム進行に応じて数フレーム遅れます。新しい結果を待つ間は直前の方向を使います。Rotation Speed を 0 にしても読み戻しの遅延は残ります。
- UE の非公開 RDG テクスチャ一覧と生成順に依存します。取得部分は `VrmLightDirectionTLV.h` にまとめています。異なる UE バージョンやレンダリング経路では再検証が必要です。分割画面、ステレオ、MRQ タイル、MegaLights、Shipping は検証対象外です。

## 検証

Win64 / D3D12 / SM6 のエディターで `VRM4U.Render.LightDirection` と `VRM4U.Render.MeshShadowCapture` を実行します。前者は新規マップを作るため、独立したテストプロセスで実行してください。ライトを挟む2点の向き、子の位置、仰角、補助ビュー、光源の移動、一方の登録解除、回転補正、消灯時の復帰、同じ強さの2灯の合成と相殺を確認します。

実装を確認した主なエンジンソースは UE 5.6〜5.9 の `Engine/Source/Runtime/` 以下にあります。

- `Renderer/Private/TranslucentLighting.cpp`、`DeferredShadingRenderer.cpp`、`SceneRendering.cpp`
- `Engine/Public/SceneView.h`、`SceneViewExtension.h`
- `RenderCore/Public/RenderGraphBuilder.h`、`RenderGraphDefinitions.h`、`RenderGraphResources.h`、`RenderGraphUtils.h`
- `RHI/Public/RHIGPUReadback.h`、`Core/Public/HAL/IConsoleManager.h`

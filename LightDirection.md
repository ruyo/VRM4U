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

[MeshShadow の設定とマテリアル](MeshShadowCapture.md) はそのまま使えます。

## 光方向の取得方法

**Vrm Light Direction → Light Source** で選びます。同じ親の下の複数の MeshShadow は測定結果を共有します。

| Light Source | GPU 追従時の影 | 光方向の求め方 |
|---|---|---|
| TLV（既定） | 前回のメインビューの結果を使用 | 半透明用の照明ボリュームと Sky Light の方向成分を合成 |
| Direct Lights | 現在のメインビューの影描画前に計算 | Directional、Point、Spot、Rect の直接光を位置・明るさ・距離減衰・向きに応じて合成 |

照明の変化をその描画で反映するには、親を **Direct Lights**、**Rotation Speed = 0** にし、子の **Use GPU Light Direction** をオンにします。補間を残したい場合は Rotation Speed を正の値にします。マテリアルや Custom ノードの変更は不要です。

## MeshShadow の追従とカメラカット

**Vrm Mesh Shadow Capture → Use GPU Light Direction** で、キャプチャごとに切り替えられます。

- **オン（既定）** では、選択した方式で取得した GPU 上の光方向から、投影位置と回転を更新します。頭ボーンの現在位置を中心に、子の相対位置と回転を反映します。通常の回転補間も GPU 上で行います。最短の追従にするには親の Rotation Speed を 0 にします。
- **オフ** では、CPU に読み戻した結果で回転するコンポーネントと同じ位置・向きで描画します。ほかの子やデバッグ表示とタイミングを合わせたい場合に使います。
- メッシュまでの間に有効な Vrm Light Direction がない場合、途中で位置・回転が Absolute の場合、初回など GPU データがまだない場合は、キャプチャ自身の Transform を使います。

メインビューのカメラカットを検出すると、最初の測定結果を補間なしで反映します。その次の測定から通常の追従速度に戻ります。Direct Lights の GPU 追従はカットと同じ描画から新しい照明に追従します。TLV はカット直後の影に前の光方向を使います。MRQ でショットの先頭から合わせたい場合は Render Warm Up Frames を有効にして、描画を伴うウォームアップを入れてください。

## 設定と Blueprint 出力

| 設定 | 初期値 | 動作 |
|---|---|---|
| Light Source | TLV | TLV または Direct Lights |
| Sky Light Weight | 1 | TLV 選択時の Sky Light の方向成分に掛ける倍率。0 で TLV だけを使用 |
| Rotation Speed | 10 | 毎秒の追従率。0 で取得済みの方向に即時回転。初めて有効な方向を受け取ったときは補間を省略 |
| Min Elevation | −90° | 光源の最低仰角。初期状態では制限なし。15° にすると水平光でも影を下向きに投影 |
| Rotation Offset | (0, 0, 0) | 仰角調整後、またはフォールバック時に加えるローカル回転 |
| Fallback Rotation | Pitch −45°、Yaw 0°、Roll 0° | 初回、消灯時、方向が相殺されたとき、範囲外などに使うワールド回転 |
| Draw Debug | オフ | 光の進行方向を矢印で表示 |

- **Has Light Direction** は十分な方向成分を取得できたかを返します。
- **Light Direction** は補正前の光の進行方向をワールド空間の単位ベクトルで返します。光源側を知りたい場合は符号を反転します。無効時はゼロです。
- **Light Strength** は方向成分の大きさを表す相対値です。均一な光や逆方向の光が相殺されると、明るい場所でも小さくなります。
- **Get Forward Vector** とデバッグ矢印は CPU 側で補正・補間した方向です。GPU 追従中の影とは更新タイミングが異なります。

## 描画条件と制限

- デスクトップの単一メインビューを対象とします。SceneCapture・反射キャプチャを測定元に使いません。計測用のシーン再描画は行いません。
- **Direct Lights** は GPUScene が必要です。最も近い親の Primitive Component の Lighting Channels を使い、親に該当するコンポーネントがなければ既定のチャンネルを使います。TLV や Affect Translucent Lighting に依存しません。
- Direct Lights は遮蔽、間接光、Sky Light、IES、Light Function を考慮しません。Rect は中心からの光として近似するため、広い面光源の近くや壁の向こうに強い光がある場面では見た目とずれることがあります。
- Direct Lights を使う場合、描画スレッドでライト一覧を一度作り、GPU で測定点ごとに一覧を走査します。計算量はライト数と測定点数の積に比例します。
- **TLV** は既存の Translucency Lighting Volume（TLV）をぼかし前に参照します。ライトの **Affect Translucent Lighting** がオフの場合、そのライトは TLV に寄与しません。TLV を無効にしている、または利用できない場合はフォールバックします。CVar は変更しません。
- 結果は照明の近似です。小さな遮蔽物、細いスポット、逆方向からの光、カメラからの距離や位置で、キャラクター表面の実際の受光とずれることがあります。
- 対象をビューごとにまとめて Compute Shader で測定します。Blueprint と通常の子コンポーネント用の結果は非同期で読み戻します。GPU の混雑やフレーム進行に応じて数フレーム遅れます。新しい結果を待つ間は直前の方向を使います。Rotation Speed を 0 にしても読み戻しの遅延は残ります。
- TLV は UE の非公開 RDG テクスチャ一覧と生成順に依存します。取得部分は `VrmLightDirectionTLV.h` にまとめています。異なる UE バージョンやレンダリング経路では再検証が必要です。分割画面、ステレオ、MRQ タイル、MegaLights、Shipping は検証対象外です。

## 検証

Win64 / D3D12 / SM6 のエディターで `VRM4U.Render.LightDirection` と `VRM4U.Render.MeshShadowCapture` を実行します。前者は新規マップを作るため、独立したテストプロセスで実行してください。ライトを挟む2点の向き、子の位置、仰角、補助ビュー、光源の移動、一方の登録解除、回転補正、消灯時の復帰、同じ強さの2灯の合成と相殺を確認します。VRoidSimple を使って GPU 追従の切り替え、カメラカット時の方向維持と補間再開、両方の描画方式の深度も確認します。

実装を確認した主なエンジンソースは UE 5.6〜5.9 の `Engine/Source/Runtime/` 以下にあります。

- `Renderer/Private/TranslucentLighting.cpp`、`DeferredShadingRenderer.cpp`、`SceneRendering.cpp`
- `Engine/Public/SceneView.h`、`SceneViewExtension.h`
- `RenderCore/Public/RenderGraphBuilder.h`、`RenderGraphDefinitions.h`、`RenderGraphResources.h`、`RenderGraphUtils.h`
- `RHI/Public/RHIGPUReadback.h`、`Core/Public/HAL/IConsoleManager.h`

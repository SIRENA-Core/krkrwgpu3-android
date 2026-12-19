# Kirikiroid2Web 移植素材清单

> 参照仓库：`/Volumes/HUAWEI-M2LITE/app/kirikiroid2-web`
> 参照 HEAD：`443ccb37b181cebe2cdc4472f0aa8c58b88ed51e`（2026-12-19 核对，工作树干净）

## motionplayer 源码（cpp/plugins/motionplayer，80 个文件）

| 文件 | 字节 | SHA-256 |
|---|---:|---|
| `cpp/plugins/motionplayer/CMakeLists.txt` | 1362 | `f4d67da23864ef8d6b6ddcaaed7d3ee582fec6317ecadd1037f56325890a4912` |
| `cpp/plugins/motionplayer/D3DAdaptor.cpp` | 10722 | `fd05ae47867ba6683f842cd35958e8360f79e415dfea8521693472a97790b308` |
| `cpp/plugins/motionplayer/D3DAdaptor.h` | 6205 | `fdd4fcdfd155c86e8fe6eae97f96a4a15ebb54504a80abc315ab8efe0f822229` |
| `cpp/plugins/motionplayer/D3DEmoteModule.h` | 2371 | `72f1f0f5ede68ffe6f0befeabf81acedf92ba279c49f9321f7fd7e90fc499e5b` |
| `cpp/plugins/motionplayer/EmoteAngleController.cpp` | 4085 | `cd43f73b65c865ea0495c7cb077869113eedd6a0bc93416ca99e8234e047bc1e` |
| `cpp/plugins/motionplayer/EmoteAngleController.h` | 3061 | `c51ebe2a8164b9cbbeaf0a1c490a275388363042e5f995233b89a5478f052d03` |
| `cpp/plugins/motionplayer/EmoteBlinkController.cpp` | 14212 | `2cd0d4386758fe89a31171c63e8b6e0161d4962954a5de101fdba7443269af18` |
| `cpp/plugins/motionplayer/EmoteBlinkController.h` | 4470 | `64b740c263c47558ff64a388f8400cd4f892d1a6b28b901d9673c748db2f66bf` |
| `cpp/plugins/motionplayer/EmoteBlinkRng.cpp` | 4463 | `2c8cff25f5d64d548b52ef7d2e71fcc061a364840ad5685850ea50d8a48218b1` |
| `cpp/plugins/motionplayer/EmoteBlinkRng.h` | 1740 | `3680ae2edf16e517b47cf9c6bc8fed48843807e9d7fa2e3dd08f16f2a75a1214` |
| `cpp/plugins/motionplayer/EmoteEngine.cpp` | 181587 | `75707be522a963104989ea418aefbf98621ce56b1b9c39b790ca59999d1eaac0` |
| `cpp/plugins/motionplayer/EmoteEngine.h` | 50287 | `a00cc6f72e4e0946221965ec042159575271fdcb9b6f746c4c0c70ef3cce8d23` |
| `cpp/plugins/motionplayer/EmoteEyebrowController.cpp` | 9414 | `4f08b226f56c460b61142419de091f828bc7cb560b27c23eb4fe8207f8115bd3` |
| `cpp/plugins/motionplayer/EmoteEyebrowController.h` | 4384 | `299703d350c6228c0b51063c572819d0287e09748c6d1c0c84a0b2484bb9aace` |
| `cpp/plugins/motionplayer/EmoteLoopController.cpp` | 915 | `971d0d20003efc7b54595c24faaa8580a89abe0257525c9cb280dea4fc08e5c2` |
| `cpp/plugins/motionplayer/EmoteLoopController.h` | 1693 | `52b099ef6771add94ffd026cfc3450434be2c01e981d636ab102975ac4e1c42b` |
| `cpp/plugins/motionplayer/EmoteMeshResolver.cpp` | 13855 | `6030e4c1b4fd26cb8ea4afa9f054dd3d6dd3d9560ba6f4df049c6c3fd1338a72` |
| `cpp/plugins/motionplayer/EmoteMeshResolver.h` | 2660 | `f5b9928a83b835891f1b98c63825d8678a922a7f9b309bc63c3d8253dc552d1c` |
| `cpp/plugins/motionplayer/EmoteMouthController.cpp` | 2879 | `35fc1872d8b2a6211a130c2d017f2f8a4911bbdc4b1a6e5e5d4267d36f55e6f5` |
| `cpp/plugins/motionplayer/EmoteMouthController.h` | 2097 | `71f26fa29ac06eec38054abe911d7e029a77dc94907ac53a74a2acee9b6b3490` |
| `cpp/plugins/motionplayer/EmotePlayer.cpp` | 38601 | `97c38ba93f60624cde0e26c532d0846d4847180b7b49d8429ad50a8624601a90` |
| `cpp/plugins/motionplayer/EmotePlayer.h` | 26285 | `d772aa4eba681f843aa9d5b1f02947f83c8b31bf4dec700a687c1e4084d565dc` |
| `cpp/plugins/motionplayer/EmoteSelectorController.cpp` | 5432 | `d9b84a0184fd4a64c5678d6216d5eb6a13b434d1c605cce803277d3f193eca62` |
| `cpp/plugins/motionplayer/EmoteSelectorController.h` | 2530 | `bb420957cd9b244c5c7254c4f9d98cdc5f958d114ae0a42fa3f92e6664cbfdc0` |
| `cpp/plugins/motionplayer/EmoteSpring.cpp` | 18268 | `b462332a2a9cc0d0e857c0e094cc091621a3c74c934a871a35443ed63be61bd0` |
| `cpp/plugins/motionplayer/EmoteSpring.h` | 6230 | `9a0ce5916879580bea20e04cb2b248fd8a424f87860a1d96f9bcb72ed56c7cb3` |
| `cpp/plugins/motionplayer/EmoteVarController.cpp` | 4645 | `b7bf1a0d35ba5b49a088faea41b3c6a10c1403697b9e2ad459fdb4663ad4da0c` |
| `cpp/plugins/motionplayer/EmoteVarController.h` | 5018 | `d095bb94b86fbea5c8dd1f5dde55fb186980630500af0feda7d51371c031602e` |
| `cpp/plugins/motionplayer/EmoteWindEmitter.cpp` | 3308 | `90dabad2125a56a0d21245e64b81468df77e1bf25df6cb1da28fd467c8c12a3d` |
| `cpp/plugins/motionplayer/EmoteWindEmitter.h` | 3646 | `bf27b64a46d990ea0b9e5019a9adc3d0ee8042e3109f7dcac4c5af51691dd9b0` |
| `cpp/plugins/motionplayer/HitTestInternal.h` | 3168 | `051a8f7ab49b75fc4beec4e449819a3a13de21cf549fa422bfbec3f57910adbb` |
| `cpp/plugins/motionplayer/MeshPoint.h` | 352 | `594a802c7a3e19bdba2d8d8d88fb0ec9108161a688a1193121f4c0f52b505c00` |
| `cpp/plugins/motionplayer/MotionBezierPatch.h` | 4484 | `e8948a6bbaba8e347f496fc28d8ffacb24146477ad5e47b5ce9c59445ba73b1a` |
| `cpp/plugins/motionplayer/MotionDispatch.h` | 31855 | `1e20ca4848e69cbdd7107f66931b42d516802d002c1191dade1885c1cdf08241` |
| `cpp/plugins/motionplayer/MotionLayerExtensions.cpp` | 57012 | `6bd827ceeb4cad41e7859d3b612ee36793e38807c9f51a018dbd0868257e0201` |
| `cpp/plugins/motionplayer/MotionLayerExtensions.h` | 6659 | `3429bfb17610ac7df7b9df2fe4161d13aa9a4d68e7303ddf07edba07a2f407f9` |
| `cpp/plugins/motionplayer/MotionNode.h` | 13887 | `239e77ba58ee407c25bb6293503ce19188755ef856d0039c85be1ad25208d29c` |
| `cpp/plugins/motionplayer/MotionNodeBridge.cpp` | 3319 | `44009426d5d0e7143a9782572a43a5d3b4a84c576970100c9ed552877592d442` |
| `cpp/plugins/motionplayer/MotionRenderBackend.cpp` | 34146 | `aa44f4f54fbd2d73d2349dd6558c6ce888edf8af5dd790c42b76d5306aa006e7` |
| `cpp/plugins/motionplayer/MotionRenderBackend.h` | 4424 | `195da8207eb144470a0332b15d59b88fc90e1c0eb6728ac923683d9f3f8dc318` |
| `cpp/plugins/motionplayer/MotionTraceWeb.h` | 7135 | `5a948df64754f0052956ce01dc3567b720b0e1aec7eb7f8718bdcbb6c59110a4` |
| `cpp/plugins/motionplayer/NodeTree.cpp` | 14544 | `43ba67314d32151b2a7a7e01670e4a45d1e0fb0ebde5f5dc00342b003d6db782` |
| `cpp/plugins/motionplayer/NodeTree.h` | 1034 | `77ba988c8225ca6be928f1454c7e654f716d8e193d6b6b04bdadd7190937a7f0` |
| `cpp/plugins/motionplayer/Player.h` | 85950 | `327e20660620064fd376ffe48b064bc61a9053624577d0e7e96beed659966872` |
| `cpp/plugins/motionplayer/PlayerCore.cpp` | 41010 | `cd16ea81040dc7fe1e032b24f9d94be22e5e548749100975e58903b3b04590ed` |
| `cpp/plugins/motionplayer/PlayerDrawDispatch.cpp` | 4266 | `393256cbfa65869bd951375186869516a83985179182240dd83e3ec71002e596` |
| `cpp/plugins/motionplayer/PlayerFrameProgress.cpp` | 61911 | `59ebb4bfc9052ead5fca15f99f9e147e9b31f6b8e623aa1880011b2593a755f9` |
| `cpp/plugins/motionplayer/PlayerInternal.h` | 18979 | `61324de2340ce6d0e8d17b83df78153dc3de1e8957266bc13778bf17594a2cf1` |
| `cpp/plugins/motionplayer/PlayerLayerQuery.cpp` | 42347 | `03a0eb9947ed7069bb74cdf604faeee1d26f196e4f45775cf2f1279f12e227fc` |
| `cpp/plugins/motionplayer/PlayerMotionLoad.cpp` | 7484 | `e68378b953e3fe553d81a699a28afd5d857fc17d58fd572565a4d0a74fda784b` |
| `cpp/plugins/motionplayer/PlayerRender.cpp` | 1977 | `66918ee139e72c31363d60de99e9dd3808ceaeff89cc1da39b65dad21a27ba5b` |
| `cpp/plugins/motionplayer/PlayerRenderExecute.cpp` | 42441 | `124985bb763aa4947ec02363a83387e6148fba7f67d06fb46bb164ae63f8fa9a` |
| `cpp/plugins/motionplayer/PlayerRenderInternal.cpp` | 65751 | `0afb9551311a1721dab09915bf027a8fc584601317e07191f021a0f7363f7883` |
| `cpp/plugins/motionplayer/PlayerRenderInternal.h` | 12049 | `21c89189bd870465eb7ef3e5ffb906980e1f278e7d7693bf3e99c680f4a54040` |
| `cpp/plugins/motionplayer/PlayerRenderItems.cpp` | 44835 | `df2f37a6836c2b8f8b8fc9907c8e740eefcf3d1e952098397af8c7c4ba12ad0c` |
| `cpp/plugins/motionplayer/PlayerRenderTargets.cpp` | 54836 | `61ad9b357c993190b936eac29a62287657ac78e1dbae9cfc66a32320ada51942` |
| `cpp/plugins/motionplayer/PlayerResource.cpp` | 46505 | `183838a1312d3ddc515c672de5a20d280ef7e74628bf93acdc4392b685056494` |
| `cpp/plugins/motionplayer/PlayerTimeline.cpp` | 13520 | `534ac8c36d07375b4d519b84ac086b9c8bd7c3702d4608e899e6db1b88331a4f` |
| `cpp/plugins/motionplayer/PlayerUpdateAnchor.cpp` | 6347 | `a97db4a39f3282999fe6b82347981abe219d6392f03c05e77a3dca535d717c04` |
| `cpp/plugins/motionplayer/PlayerUpdateChildMotion.cpp` | 18413 | `48e89a6354f32c70c9fdcec7de847f4a04cd7e96e9114889feaad92b75a93cdc` |
| `cpp/plugins/motionplayer/PlayerUpdateGeometry.cpp` | 32791 | `1f371889eabf5e02b6db4c1e9075558fbae07185d8fb8c928c811805c704ee75` |
| `cpp/plugins/motionplayer/PlayerUpdateLayerEval.cpp` | 73329 | `8323d5ec7155b1f582c77b093f91b32d0105015c56853425847ed99caf7c52f0` |
| `cpp/plugins/motionplayer/PlayerUpdateLayers.cpp` | 3502 | `84f9c2b5356ea8f7a0beeffa658072ba1eee5a32263a9ed8f695cf6132a03b1b` |
| `cpp/plugins/motionplayer/PlayerUpdateLayersInternal.h` | 39418 | `3478e6ff1d1fd48ece1208a8f7d2dc81af340c313fe0f699600b2d082c1fdf91` |
| `cpp/plugins/motionplayer/PlayerUpdateParticles.cpp` | 43201 | `b1466f95a5906a46380441a7b664b896ff654bced96ca5c4ac78ceca9bf0ea5d` |
| `cpp/plugins/motionplayer/PlayerVariable.cpp` | 17845 | `9b6ea2e172218b786b286dbe87476eadf2c3db2a724d198c161510590c8b4661` |
| `cpp/plugins/motionplayer/PrivateMotionGLL.cpp` | 23482 | `dded667fe99fb0f929c1fbd5b8310fbbf5a3d3e6049be4a08ee4712ed217cd2a` |
| `cpp/plugins/motionplayer/PrivateMotionGLL.h` | 1899 | `df9a9796ab8f5d1f8946c74f2d56877b77b576be37c7a7fb0656e5f8cf16c5b5` |
| `cpp/plugins/motionplayer/ResourceManager.cpp` | 29008 | `ad47ce9227fb039a066bb5949ed45e2f431f17b5dac02ac2e03433353bd28470` |
| `cpp/plugins/motionplayer/ResourceManager.h` | 7718 | `25f4a081030b5b9ca3e65c80ac82b0bed5988b5806f7bb2cb4e57ec5489eafa6` |
| `cpp/plugins/motionplayer/RuntimeSupport.cpp` | 22876 | `6e2d17538c9e3711e58979e7fca6a757aa0853b95870f5653d2b4ad91022877b` |
| `cpp/plugins/motionplayer/RuntimeSupport.h` | 10754 | `ed98a601723f8c5c1bfccda7c95a5a6b20f5bc9bfebea268e5b718acc3035e72` |
| `cpp/plugins/motionplayer/SeparateLayerAdaptor.cpp` | 16696 | `641498572041b9697b9c99f68dfb2f4cb39547ccdc333a39e6d7ad6505a792aa` |
| `cpp/plugins/motionplayer/SeparateLayerAdaptor.h` | 4958 | `0faf1f6bd68057ad3c88b822323eeb57f5d8fc81ab4d42da20794db2cdde0bc5` |
| `cpp/plugins/motionplayer/SourceCache.cpp` | 37019 | `9a034d1c3a034c135ebccbf0300da58a2b6e87e3a37674dd6c735560085ed8c4` |
| `cpp/plugins/motionplayer/SourceCache.h` | 12271 | `7df873b25431c6db0d0e1558bbe04a0d42ad3ff8894a5e7bbd13b36b69b5a6ae` |
| `cpp/plugins/motionplayer/internal/player_containers.h` | 5025 | `ac8765064801a86158b24e0437c92ff4284c61b93c4d20a0402e6d4608efbb03` |
| `cpp/plugins/motionplayer/internal/ttstr_hash.h` | 4801 | `556f3404f00815c73b211b5cdccdcfd1ddf90046947907454513f56c1445ee67` |
| `cpp/plugins/motionplayer/internal/value_structs.h` | 7192 | `c50791874fbcd6599eefd41d2c8075e88fc21342aa42d94301c5d1c34ae9c780` |
| `cpp/plugins/motionplayer/main.cpp` | 38941 | `05a61df51d30f72afdd4128c78a260b0686af3b0661ac411ba8cef388422ac1b` |

## psbfile 源码（cpp/plugins/psbfile，10 个文件）

| 文件 | 字节 | SHA-256 |
|---|---:|---|
| `cpp/plugins/psbfile/CMakeLists.txt` | 268 | `f90ff933b3880fbd3c869a7c1351f8c00abc329ac6201b36ba2574c1253dd8b4` |
| `cpp/plugins/psbfile/PSBDispatch.h` | 5606 | `f4febe54b7b30b4978c76640f3f728bc6beef0a340a7400f45e446844061ad76` |
| `cpp/plugins/psbfile/PSBFile.cpp` | 30152 | `a9bec0b0ba47373e68606ac16db1c1cf4eb0d3f4f1b4051f6c354a1574948dc0` |
| `cpp/plugins/psbfile/PSBMedia.cpp` | 8703 | `56d6039788e7b756cde95a9d0e8b61cdcbbc950c15f11efba138e427e3628bc6` |
| `cpp/plugins/psbfile/PSBMedia.h` | 1737 | `a4f28540b87719cdd1976ddc69117a058f87e8fbac1623669923cfbdf53b72f4` |
| `cpp/plugins/psbfile/PSBMediaRegistry.cpp` | 347 | `b2f2e377b6bcfe4b236c9e30aff29def873cd079b926ca88389d23b8fd1aea42` |
| `cpp/plugins/psbfile/PSBMediaRegistry.h` | 34 | `c07eab1df17f409efcf7cb8943ded97dd1c407304e8f13e67bb5b3e14a42ca35` |
| `cpp/plugins/psbfile/PSBPackedInternal.h` | 12120 | `a3086438780ffc4b79c1b15a2cb1e9ad5023497423b62d46fdc88b0de04eb2e7` |
| `cpp/plugins/psbfile/PSBRawFile.cpp` | 23317 | `f759b62b1590666202af675b0054b7f24388ccc7a156b2e08d4edb572a7bd469` |
| `cpp/plugins/psbfile/PSBRawFile.h` | 6859 | `9ed69fb1e4932ebddfd20bebb11586d72a32651a15ce74c0f14aa77dc7062098` |

## psdfile 源码（cpp/plugins/psdfile，24 个文件）

| 文件 | 字节 | SHA-256 |
|---|---:|---|
| `cpp/plugins/psdfile/CMakeLists.txt` | 345 | `bdebac0983960ddaf06c2ba1cf331d881466b07a888dd56eff27326e36950f51` |
| `cpp/plugins/psdfile/main.cpp` | 7164 | `65a457e45b10324ed899ac17ce512ac80d4e04b3b3c9a3a78dead64554811026` |
| `cpp/plugins/psdfile/manual.tjs` | 9276 | `ff3337a48adb1943a0e2a2d6a63e50a9c7b075ddf9a56b86a0f337bad37f0150` |
| `cpp/plugins/psdfile/psdclass.cpp` | 30732 | `18c96861c19b1c6c9dc7287906429b018cbf50db320427a97566aceb5f2b4009` |
| `cpp/plugins/psdfile/psdclass.h` | 6574 | `63cbc36f9a354f47676d4afc57f10bf11a4874fdb7bba3bbf105abb1a7c1b700` |
| `cpp/plugins/psdfile/psdclass_loadmem.cpp` | 1671 | `b3d6523235088d23f7008d03bfa2ef06081ed47bf6bca465e5039ed20f948799` |
| `cpp/plugins/psdfile/psdclass_loadstream.cpp` | 4423 | `1ba6bdba2239754cabace824cfc6306d53c0803bfc366fb876c9b1949dc2c109` |
| `cpp/plugins/psdfile/psdclass_loadstreambase.cpp` | 1511 | `5ade53d2b16e82b8a57a6b2dd12ae7c4fe374554a67aaf6e154f0a089aa94ffc` |
| `cpp/plugins/psdfile/psdparse/CMakeLists.txt` | 371 | `3bd641203c784ed465d8676819d63160203cf05294e0ea72a4b1a8305fc31fa9` |
| `cpp/plugins/psdfile/psdparse/bmp.cpp` | 1958 | `9ea76e9af64d3d060c6943d08046c56e640068bd71355abba7f813156a662b51` |
| `cpp/plugins/psdfile/psdparse/psdbase.h` | 2741 | `8e23006dc565c4cad5f82619423466151c26297d19de63fe3719db270ea9bef5` |
| `cpp/plugins/psdfile/psdparse/psddata.h` | 14959 | `dd004ee244ac14d715f8e086058a778f2550a1f6a222911993d8a7fff13bbcc2` |
| `cpp/plugins/psdfile/psdparse/psddesc.cpp` | 7797 | `1001f79b84f41fa6577dce9f2096d57a5e0bacb3a2cacc0186d19c2b98269ba8` |
| `cpp/plugins/psdfile/psdparse/psddesc.h` | 15589 | `201610cd7aae66f20e869b7d5ccd19ba0794b050083d866f923758b98c1a4a95` |
| `cpp/plugins/psdfile/psdparse/psdfile.cpp` | 1188 | `04fbf8fc25750795a8f17618333158678ce0466b1faf82ac1a6f3165e63e1b82` |
| `cpp/plugins/psdfile/psdparse/psdfile.h` | 1698 | `0fe75e0d3a989393adffa9f85c2ce6792bae6fb111e4519e7536312762eaddc7` |
| `cpp/plugins/psdfile/psdparse/psdimage.cpp` | 46800 | `6ae90938dd95fa86a90108f21814242de56285129bdbd6c5b2bbcff3813f5a86` |
| `cpp/plugins/psdfile/psdparse/psdlayer.cpp` | 4374 | `cea0ae699a3fe62b1daa26262db02ddd233ed767181dc098c98dca066b3ab635` |
| `cpp/plugins/psdfile/psdparse/psdlayer.h` | 624 | `0cf52676aab6f3f6cbcd5db84bc1055b894e6f45c7b75d868623d5bf52085c54` |
| `cpp/plugins/psdfile/psdparse/psdparse.cpp` | 29279 | `3502008fea84ebbfa47003de2418d50ea1d8bfa0f3473f42eba5126ef3505314` |
| `cpp/plugins/psdfile/psdparse/psdparse.h` | 25738 | `c48aaf3d9a08aafd8ee6f7bcd8c91b11a4ff54750d9af023f904b72012068457` |
| `cpp/plugins/psdfile/psdparse/psdresource.cpp` | 6699 | `0d1d5e69cb92d137da8f29d8cfecec93c8e10447f453ace973a93796ac0dc611` |
| `cpp/plugins/psdfile/psdparse/psdresource.h` | 459 | `60e4fd1921efabc68e61ca860f3f8227d15aadc6b5d473183f918128c520c6ed` |
| `cpp/plugins/psdfile/readme.txt` | 3065 | `85355a95c48ec46c091d4c1049810c17ef6509ac6a57f3a97ae82001009e0164` |

## 测试（tests/unit-tests/plugins，7 个文件）

| 文件 | 字节 | SHA-256 |
|---|---:|---|
| `tests/unit-tests/plugins/CMakeLists.txt` | 1225 | `5f22604e5751b73e6199723ff634588bf87509d36bec5b8cac340032a368e2af` |
| `tests/unit-tests/plugins/alphamovie-dll.cpp` | 4586 | `39a2284920291067f91f38b340297bdef904bee1045eb764ccfff65484f2a6d1` |
| `tests/unit-tests/plugins/lzfs-dll.cpp` | 4840 | `901b1dca5a2d4c8a8b66346041e4e448e38302e432c67d55034a7cc965f62b4b` |
| `tests/unit-tests/plugins/main.cpp` | 425 | `6aab3f5ef3bed26599bcf1dd26045f538e67ac5f2577fe39f44f7fdffba5a561` |
| `tests/unit-tests/plugins/motionplayer-dll.cpp` | 1413287 | `d28dcafaca741bcac8297db387bc62d1d20ec512a8ef53248f6f7137bd0f53af` |
| `tests/unit-tests/plugins/motionplayer-ttstr-hash-test.cpp` | 15458 | `e5e66abd9445d5c598eabf83e9a556814fc17227e3c6a80848463836699517a8` |
| `tests/unit-tests/plugins/psbfile-dll.cpp` | 29063 | `398476df14988bfe86b88b4eafe98bc220578d5b04ef6ada053702b765ff692c` |

## 单文件

| 文件 | 字节 | SHA-256 |
|---|---:|---|
| `cpp/plugins/lzfs.cpp` | 5941 | `098d7383444e77282b02af9e9994868e2b287dd2845d8e92c14a7d04109763f3` |
| `cpp/core/base/KAGParser.cpp` | 117973 | `373bbed22842975ea2fb6ca830eafb230f437a596707ba8f70ba78f029bcd824` |


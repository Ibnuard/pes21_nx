/* ABI gates for the compatible 5.3.0 native runtime. */
static int mini_pitch_guard_bytes(so_module *module, uintptr_t address,
                                  uint32_t size, uint32_t wanted) {
  if (address > module->load_size || size > module->load_size - address) return 0;
  const uint8_t *bytes = (const uint8_t *)module->load_base + address;
  uint32_t hash = 2166136261u;
  for (uint32_t i = 0; i < size; ++i) hash = (hash ^ bytes[i]) * 16777619u;
  return hash == wanted;
}
static uintptr_t mini_pitch_guard_symbol(so_module *module, const char *name,
                                         uint32_t size, uint32_t hash) {
  uintptr_t rx = so_try_find_addr_rx(module, name);
  uintptr_t base = (uintptr_t)module->load_virtbase;
  if (!rx || rx < base || !mini_pitch_guard_bytes(module, rx - base, size, hash)) return 0;
  return rx;
}
static uintptr_t *mini_pitch_net_slot(so_module *module, uintptr_t native) {
  uintptr_t rx = so_try_find_addr_rx(module, "_ZTV9UEGoalNet");
  uintptr_t base = (uintptr_t)module->load_virtbase;
  if (!rx || rx < base) return NULL;
  uintptr_t offset = rx - base;
  if (offset > module->load_size ||
      15u * sizeof(uintptr_t) > module->load_size - offset) return NULL;
  uintptr_t table = (uintptr_t)module->load_base + offset;
  for (unsigned i = 2; i < 15; ++i) {
    uintptr_t *slot = (uintptr_t *)(table + i * sizeof(uintptr_t));
    if (*slot == native) return slot;
  }
  return NULL;
}
static void mini_soccer_pitch_install(so_module *module) {
  mini_soccer_set_capability(MINI_SOCCER_CAP_PITCH, 0);
  if (!module || !module->load_base || !module->load_virtbase) return;
#define MINI_PITCH_BIND(target, symbol, size, hash) do { \
  target = (void *)mini_pitch_guard_symbol(module, symbol, size, hash); \
  if (!target) goto unavailable; \
} while (0)
  MINI_PITCH_BIND(mini_pitch_general_original,
      "_ZN9game_mode13MatchListener23SetGeneralInfoFromTmpdbEv", 2924u, 0x5404090cu);
  MINI_PITCH_BIND(mini_pitch_field_ctor,
      "_ZN5match8registry9FieldInfoC1Ev", 56u, 0x66ec9f68u);
  MINI_PITCH_BIND(mini_pitch_write_lock,
      "_ZN6common8Registry7Manager9WriteLockEPNS0_4BaseEPPv", 60u, 0x3d07053eu);
  MINI_PITCH_BIND(mini_pitch_write_unlock,
      "_ZN6common8Registry7Manager11WriteUnlockEPNS0_4BaseE", 4u, 0xccfdfb85u);
  MINI_PITCH_BIND(mini_pitch_goal_original,
      "_ZN5cobra3And9PhManager9SetupGoalEN3fox4PathEjjimj", 772u, 0x6dfaf2bdu);
  MINI_PITCH_BIND(mini_pitch_collision_matrix,
      "_ZN3fox3geo18CollisionReference14SetWorldMatrixERKN10Vectormath3Aos7Matrix4E", 136u, 0x3cf1f4f5u);
  MINI_PITCH_BIND(mini_pitch_net_vertex_original,
      "_ZN9UEGoalNet12SetNetVertexEfffff", 212u, 0x120da139u);
  MINI_PITCH_BIND(mini_pitch_rope_vertex_original,
      "_ZN9UEGoalNet13SetRopeVertexEfffff", 212u, 0xa61ff228u);
  MINI_PITCH_BIND(mini_pitch_impulse_original,
      "_ZN4draw7GoalNet17SetGoalnetImpulseENS0_10InOutStateERKN4math7Vector3Efb", 1988u, 0x1b3346f5u);
  MINI_PITCH_BIND(mini_pitch_actor_class,
      "_ZN16AStaticMeshActor21GetPrivateStaticClassEv", 168u, 0xadd6421du);
  MINI_PITCH_BIND(mini_pitch_component_class,
      "_ZN20UStaticMeshComponent21GetPrivateStaticClassEv", 172u, 0x051623b6u);
  MINI_PITCH_BIND(mini_pitch_get_actors,
      "_ZN16UGameplayStatics19GetAllActorsOfClassEPK7UObject11TSubclassOfI6AActorER6TArrayIPS4_17FDefaultAllocatorE", 452u, 0xf4a148f4u);
  MINI_PITCH_BIND(mini_pitch_name,
      "_ZNK5FName8ToStringER7FString", 500u, 0x9448991eu);
  MINI_PITCH_BIND(mini_pitch_free,
      "_ZN7FMemory4FreeEPv", 156u, 0x3efe181bu);
  MINI_PITCH_BIND(mini_pitch_weak_assign,
      "_ZN14FWeakObjectPtraSEPK7UObject", 84u, 0x8dbf3c28u);
  MINI_PITCH_BIND(mini_pitch_weak_get,
      "_ZNK14FWeakObjectPtr3GetEv", 152u, 0x6289169au);
  MINI_PITCH_BIND(mini_pitch_location,
      "_ZNK15USceneComponent23K2_GetComponentLocationEv", 16u, 0x2db07700u);
  MINI_PITCH_BIND(mini_pitch_scale,
      "_ZNK15USceneComponent20K2_GetComponentScaleEv", 16u, 0xd69c8324u);
  MINI_PITCH_BIND(mini_pitch_set_location,
      "_ZN6AActor16SetActorLocationERK7FVectorbP10FHitResult13ETeleportType", 176u, 0xf1c464afu);
  MINI_PITCH_BIND(mini_pitch_set_scale,
      "_ZN6AActor15SetActorScale3DE7FVector", 16u, 0x826fd72fu);
  MINI_PITCH_BIND(mini_pitch_set_mobility,
      "_ZN15USceneComponent11SetMobilityEN18EComponentMobility4TypeE", 452u, 0x93a59599u);
  MINI_PITCH_BIND(mini_pitch_reregister_begin,
      "_ZN27FComponentReregisterContextC2EP15UActorComponent", 212u, 0x0ba4d03du);
  MINI_PITCH_BIND(mini_pitch_reregister_end,
      "_ZN27FComponentReregisterContextD2Ev", 188u, 0xd015b0d3u);
  MINI_PITCH_BIND(mini_pitch_camera_area_original,
      "_ZN5match6camera4demo11DcPitchData8GetArea1ERKN4math7Vector3E", 84u, 0xd9c23286u);
  MINI_PITCH_BIND(mini_pitch_camera_original[0],
      "_ZN5match6camera4demo11DcPitchData9GetFieldXEv", 12u, 0x59f76254u);
  MINI_PITCH_BIND(mini_pitch_camera_original[1],
      "_ZN5match6camera4demo11DcPitchData9GetFieldZEv", 12u, 0x88c64b80u);
  MINI_PITCH_BIND(mini_pitch_camera_original[2],
      "_ZN5match6camera4demo11DcPitchData8GetGoalWEv", 12u, 0x70c8e8ccu);
  MINI_PITCH_BIND(mini_pitch_camera_original[3],
      "_ZN5match6camera4demo11DcPitchData12GetGoalAreaXEv", 12u, 0x563ac364u);
  MINI_PITCH_BIND(mini_pitch_camera_original[4],
      "_ZN5match6camera4demo11DcPitchData12GetGoalAreaZEv", 12u, 0x896c7d90u);
  MINI_PITCH_BIND(mini_pitch_camera_original[5],
      "_ZN5match6camera4demo11DcPitchData15GetPenaltyAreaXEv", 12u, 0x540cd29cu);
  MINI_PITCH_BIND(mini_pitch_camera_original[6],
      "_ZN5match6camera4demo11DcPitchData15GetPenaltyAreaZEv", 12u, 0xe1fe9748u);
  MINI_PITCH_BIND(mini_pitch_camera_original[7],
      "_ZN5match6camera4demo11DcPitchData16GetCenterCircleREv", 8u, 0x28d18a7bu);
#undef MINI_PITCH_BIND
  if (!mini_pitch_guard_symbol(module,
      "_ZN9game_mode13MatchListener12InitRegistryEPKN5cobra4game7ContextE", 6292u, 0xfb9ce355u)) goto unavailable;
  if (!mini_pitch_guard_symbol(module,
      "_ZN4draw7GoalNet11UpdateModelEv", 840u, 0xfe77a1eeu)) goto unavailable;
  if (!mini_pitch_guard_symbol(module,
      "_ZN3fox3geo15CollisionObject14SetWorldMatrixERKN10Vectormath3Aos7Matrix4E", 272u, 0xf022d1b6u)) goto unavailable;
  if (!mini_pitch_guard_symbol(module,
      "_ZN3fox3geo19GeoDynamicCollision18QueueRequestMatrixEPNS0_15CollisionObjectERKN10Vectormath3Aos7Matrix4E", 516u, 0xd3eb6a99u)) goto unavailable;
  if (!mini_pitch_guard_symbol(module,
      "_ZN3fox3geo15CollisionObject17UpdateWorldMatrixERKN10Vectormath3Aos7Matrix4E", 84u, 0xe8015265u)) goto unavailable;
  if (!mini_pitch_guard_symbol(module,
      "_ZN3fox3geo19GEO_GeomGetBoxParamEPKNS0_10GeoPrimBoxEPN10Vectormath3Aos7Vector3ES7_PNS5_7Matrix4ES9_", 908u, 0x7a3b3378u)) goto unavailable;
  mini_pitch_world = (void *)so_try_find_addr_rx(module, "GWorld");
  if (!mini_pitch_world) goto unavailable;
  uintptr_t *net_slot = mini_pitch_net_slot(module, (uintptr_t)mini_pitch_net_vertex_original);
  uintptr_t *rope_slot = mini_pitch_net_slot(module, (uintptr_t)mini_pitch_rope_vertex_original);
  if (!net_slot || !rope_slot) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x38fc8f0u, 16u, 0x6c8f2147u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x383ba20u, 16u, 0xf830bba4u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x38e4c80u, 16u, 0x98e76215u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x37fa360u, 16u, 0x73c95859u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x3914a70u, 16u, 0xd2223aa3u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x38b15a0u, 16u, 0x694cac0eu)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x38eee90u, 16u, 0x2b40d1b5u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x38fea60u, 16u, 0x561d29efu)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x37e8c70u, 16u, 0x315f9115u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x38fa2e0u, 16u, 0x43064675u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x38907e0u, 16u, 0xc0b653c6u)) goto unavailable;
  if (!mini_pitch_guard_bytes(module, 0x3930490u, 16u, 0x03a9ce3au)) goto unavailable;
  hook_arm64((uintptr_t)module->load_base + 0x38fc8f0u, (uintptr_t)mini_pitch_general);
  hook_arm64((uintptr_t)module->load_base + 0x383ba20u, (uintptr_t)mini_pitch_goal);
  hook_arm64((uintptr_t)module->load_base + 0x38e4c80u, (uintptr_t)mini_pitch_impulse);
  hook_arm64((uintptr_t)module->load_base + 0x37fa360u, (uintptr_t)mini_pitch_camera_area);
  hook_arm64((uintptr_t)module->load_base + 0x3914a70u, (uintptr_t)mini_pitch_camera_0);
  hook_arm64((uintptr_t)module->load_base + 0x38b15a0u, (uintptr_t)mini_pitch_camera_1);
  hook_arm64((uintptr_t)module->load_base + 0x38eee90u, (uintptr_t)mini_pitch_camera_2);
  hook_arm64((uintptr_t)module->load_base + 0x38fea60u, (uintptr_t)mini_pitch_camera_3);
  hook_arm64((uintptr_t)module->load_base + 0x37e8c70u, (uintptr_t)mini_pitch_camera_4);
  hook_arm64((uintptr_t)module->load_base + 0x38fa2e0u, (uintptr_t)mini_pitch_camera_5);
  hook_arm64((uintptr_t)module->load_base + 0x38907e0u, (uintptr_t)mini_pitch_camera_6);
  hook_arm64((uintptr_t)module->load_base + 0x3930490u, (uintptr_t)mini_pitch_camera_7);
  *net_slot = (uintptr_t)mini_pitch_net_vertex;
  *rope_slot = (uintptr_t)mini_pitch_rope_vertex;
  mini_pitch_installed = 1;
  mini_soccer_set_capability(MINI_SOCCER_CAP_PITCH, 1);
  scene_runtime_note("mini soccer geometry", "Field, collision, nets, camera and scene adapters installed");
  return;
unavailable:
  scene_runtime_note("mini soccer geometry", "Native geometry ABI unavailable; experiment disabled");
}

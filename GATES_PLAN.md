# Remaining Gates Execution Plan

## Phase 1: M7 - Encrypted Restore to 2nd Physical Drive
- [ ] Test vault_encryption with second physical USB drive
- [ ] Verify byte-for-byte restore on different physical media
- [ ] Test wrong password / corruption detection on physical media

## Phase 2: M7 - VPN Client (WireGuard)
- [ ] Create vpn_client component with WireGuard implementation
- [ ] Integrate with link component for AP/STA coexistence
- [ ] Test VPN tunnel establishment and traffic routing
- [ ] Test private off-network access via VPN

## Phase 3: M5 - Auto-Rearm on Boot
- [ ] Modify nim_schedule.py to support auto-rearm on boot
- [ ] Modify nim_bench.c to persist schedule across reboot
- [ ] Test cold boot -> auto-rearm -> execute scheduled report

## Phase 4: M5 - Real Provider Outage/Recovery
- [ ] Test with actual provider outage (network disconnect)
- [ ] Verify bounded retries and proposal staging
- [ ] Test recovery when provider returns

## Phase 5: M7 - Physical Restore to 2nd Drive
- [ ] Test encrypted snapshot restore to second physical USB drive
- [ ] Verify byte-for-byte integrity on different physical media
- [ ] Test with vault_key encryption

## Phase 5: M8 - External Assistant Handoff
- [ ] Complete handoff to second assistant (Codex/Claude)
- [ ] Test cursor replay, idempotent contributions
- [ ] Verify access limitations work

## Phase 6: M9 - Vector Index Rebuild/Fallback
- [ ] Test vector index rebuild after corruption
- [ ] Test fallback to trigram hybrid when vector incompatible
- [ ] Benchmark rebuild performance

## Phase 7: M10 - Power/Stability/Security
- [ ] Measure power consumption over 24h+
- [ ] Run 24h+ stability test
- [ ] Security review (audit attack surfaces)
- [ ] Full end-to-end demo with real agents, real provider, real network

## Phase 8: Full End-to-End Demo
- [ ] Run complete e2e with real agents, real provider, real network
- [ ] Document all gates with evidence
- [ ] Update PROGRESS.md with completion evidence

---

## Immediate Next Steps (Priority Order):
1. Run existing tests to establish baseline
2. Test encrypted restore to 2nd physical drive (M7)
3. Implement VPN client (M7)
3. Implement auto-rearm on boot (M5)
4. Test real provider outage/recovery (M5)
5. Complete assistant handoff (M8)
6. Test vector index rebuild/fallback (M9)
6. Power/stability measurements (M10)
7. Full e2e demo (M10)

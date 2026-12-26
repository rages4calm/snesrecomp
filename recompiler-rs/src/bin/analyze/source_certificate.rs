//! Design A: certify the converged analysis by an uncached replay.
//! This pass never supplies graphs or facts to code generation.

use super::*;

#[derive(Default)]
struct NodeReads {
    reads: source_reads::Reads,
    dependencies: BTreeSet<VariantKey>,
    reasons: Vec<String>,
    discovery_witness: Option<VariantKey>,
    compiled_support: bool,
    support_instructions: Vec<(usize, usize)>,
}

fn proof_node(key: VariantKey) -> NodeSummary {
    NodeSummary {
        key,
        disposition: "proof_only",
        instruction_count: 0,
        min_pc24: key.pc24,
        max_pc24: key.pc24,
        demands: Vec::new(),
        reasons: Vec::new(),
        insns: std::sync::Arc::new(Vec::new()),
    }
}

fn resolve_node(
    mapping: RomMapping,
    key: VariantKey,
    nodes: &BTreeMap<VariantKey, NodeSummary>,
) -> Option<VariantKey> {
    if nodes.contains_key(&key) {
        return Some(key);
    }
    mirror_pc24(mapping, key.pc24)
        .map(|p| VariantKey::new(p, key.m, key.x))
        .filter(|k| nodes.contains_key(k))
}

/// The equation the analyzer's final round derives for this graph, or None
/// where it derives none.
///
/// A graph that stops at an unproven call gets the analyzer's probe
/// equation (the summary-edge rule): the code after such a call is decoded
/// only for exits already discovered for that callee, and the equation holds
/// only if the callee's solved exits equal them. Every callee left unproven
/// at the fixed point has no published fact, so its discovered exits are
/// not facts either; the replay discovers none. The probe then decodes
/// nothing past the call, which is the final graph itself, and the equation
/// requires the callee to be proven non-returning. Replaying the older rule
/// instead (assume the callee keeps its entry width) certified exits the
/// analyzer never published, and consumed facts that no published decode
/// consumes, such as inline-argument counts past an unproven call.
fn replay_equation(graph: &FunctionDecodeGraph, node: &NodeSummary) -> Option<ExitEquation> {
    if node.reasons.iter().any(|r| r == "structural_poison")
        || !graph.unresolved_indirects.is_empty()
        || !graph.suppressed_indirect_calls.is_empty()
        || graph
            .insns()
            .iter()
            .any(|d| d.insn.mnem == "BRK" && !graph.data_region_exec_pcs.contains(&d.insn.addr))
    {
        return None;
    }
    if graph.authority_conflict {
        return None;
    }
    let (local_modes, dependencies) = function_exit_mx_equation(graph);
    Some(ExitEquation {
        local_modes: local_modes.into_iter().collect(),
        dependencies: dependencies.into_iter().collect(),
        assumptions: BTreeSet::new(),
        noreturn_requirements: truncated_noreturn_requirements(graph),
        partial_calls: graph
            .unknown_callee_exit_sites
            .iter()
            .map(|&(_, p, m, x)| ((p & 0xFFFFFF, m & 1, x & 1), BTreeSet::new()))
            .collect(),
    })
}

/// The exit the analyzer publishes for a node whose graph yields no
/// equation (an unresolved indirect edge or an executed BRK): its direct
/// return widths composed with already-known callee exits. The analyzer
/// computes this from the graph and the published callee facts; the replay
/// uses only facts it has itself reproduced.
fn replay_direct_exit(
    graph: &FunctionDecodeGraph,
    node: &NodeSummary,
    exact: &HashMap<ExitDependency, (u8, u8)>,
    sets: &HashMap<ExitDependency, Vec<(u8, u8)>>,
) -> Option<Vec<(u8, u8)>> {
    // The analyzer withdraws such a fact from a truncated or unproven graph,
    // and these graphs never have a recursive solution to keep it.
    if !graph.unknown_callee_exit_sites.is_empty()
        || node.reasons.iter().any(|r| {
            r == "structural_poison"
                || r == "unproven_callee_exit"
                || r == "truncated_call_continuation"
        })
    {
        return None;
    }
    if let (Some(m), Some(x)) = analyze_function_exit_mx(graph, Some(exact)) {
        return Some(vec![(m & 1, x & 1)]);
    }
    let mut modes = analyze_function_exit_mx_modes_with_sets(graph, Some(exact), Some(sets))?;
    modes.sort();
    modes.dedup();
    // A single mode is only ever published through the exact analysis.
    (modes.len() != 1).then_some(modes)
}

#[derive(Clone, Copy)]
pub(super) struct FinalFacts<'a> {
    pub exact: &'a HashMap<ExitDependency, (u8, u8)>,
    pub sets: &'a HashMap<ExitDependency, Vec<(u8, u8)>>,
    pub helpers: &'a HashMap<u32, String>,
    pub inline_args: &'a HashMap<u32, i32>,
}

pub(super) fn certify(
    inputs: &Inputs,
    rom: &[u8],
    max_insns: usize,
    nodes: &BTreeMap<VariantKey, NodeSummary>,
    final_graphs: &BTreeMap<VariantKey, Arc<FunctionDecodeGraph>>,
    facts: FinalFacts<'_>,
) -> Result<Value, String> {
    let FinalFacts {
        exact,
        sets,
        helpers,
        inline_args,
    } = facts;
    let program_recording = source_reads::Recording::new(rom);
    let mapping = detect_rom_mapping(&rom[..inputs.rom_image_size]);
    let architectural_entries = architectural_roots(&rom[..inputs.rom_image_size]);
    let program_reads = program_recording.finish();
    // Discovery determines which keys are emitted, never the entry context
    // of a body's decode. Keep the witness for regeneration proofs only;
    // a still-valid body does not depend on the caller that discovered it.
    let mut reached = inputs.roots.clone();
    let mut frontier = reached.clone();
    let mut parents = BTreeMap::new();
    while let Some(parent) = frontier.pop_first() {
        let Some(node) = nodes.get(&parent) else {
            continue;
        };
        for edge in &node.demands {
            if edge.resolution != "aot_exact" {
                continue;
            }
            if let Some(target) = edge.target {
                if nodes.contains_key(&target) && reached.insert(target) {
                    parents.insert(target, parent);
                    frontier.insert(target);
                }
            }
        }
    }
    // Facts can outlive a reachability node. Their producer is replayed as
    // a proof-only node, without adding anything to the generated program.
    let mut proof_nodes = nodes.clone();
    for &(pc24, m, x) in exact.keys().chain(sets.keys()) {
        let key = VariantKey::new(pc24, m, x);
        proof_nodes.entry(key).or_insert_with(|| proof_node(key));
    }
    let poisoned = nodes
        .iter()
        .filter(|(_, n)| n.reasons.iter().any(|r| r == "structural_poison"))
        .map(|(k, _)| (k.pc24, k.m, k.x))
        .collect();
    let mut rows = BTreeMap::new();
    let mut equations = BTreeMap::new();
    let mut direct = BTreeMap::new();
    let mut pending_nodes: BTreeSet<_> = proof_nodes.keys().copied().collect();
    while let Some(key) = pending_nodes.pop_first() {
        let node = proof_nodes[&key].clone();
        let recording = source_reads::Recording::new(rom);
        // The dispatch row also consumes this entry's inline-argument count.
        // A proof-only producer has no row and emits nothing.
        let program_node = nodes.contains_key(&key);
        if program_node {
            source_reads::fact("inline", key.pc24, key.m, key.x);
        }
        let bank = key.pc24 >> 16;
        let pc = key.pc24 & 0xFFFF;
        let end = entry_end(inputs, mapping, key.pc24);
        let siblings = sibling_entries(inputs, mapping, key.pc24);
        let env = node_env(inputs, mapping, max_insns, facts, key.pc24, &siblings);
        let support_mirror = mirror_pc24(mapping, key.pc24);
        let mut row = NodeReads {
            discovery_witness: parents.get(&key).copied(),
            compiled_support: helpers.contains_key(&key.pc24)
                || support_mirror.is_some_and(|pc| helpers.contains_key(&pc))
                || inline_args
                    .get(&key.pc24)
                    .copied()
                    .or_else(|| support_mirror.and_then(|pc| inline_args.get(&pc).copied()))
                    .is_some_and(|n| n != 0),
            ..Default::default()
        };
        let replay = catch_unwind(AssertUnwindSafe(|| {
            decode_function(rom, bank, pc, key.m, key.x, end, &env)
        }));
        match replay {
            Err(_) => row
                .reasons
                .push("uncached final-state decode did not complete".into()),
            Ok(graph) => {
                // A positive trampoline/inline-argument contract is replaced
                // by native caller C. Its instructions remain a callback
                // footprint even when it has no standalone native body.
                if row.compiled_support {
                    row.support_instructions = graph
                        .insns()
                        .iter()
                        .map(|di| {
                            (
                                addr_to_rom_offset(
                                    mapping,
                                    di.insn.addr >> 16,
                                    di.insn.addr & 0xffff,
                                    &inputs.reloc_regions,
                                ),
                                di.insn.length as usize,
                            )
                        })
                        .collect();
                }
                if nodes.contains_key(&key) {
                    let summary = summarize(key, &graph, inputs, rom, mapping, &poisoned, false);
                    if summary.demands != node.demands {
                        return Err(format!(
                            "{}: final discovery edges differ in source replay",
                            key.manifest_key()
                        ));
                    }
                }
                match final_graphs.get(&key).filter(|_| nodes.contains_key(&key)) {
                    None if !nodes.contains_key(&key) => {}
                    None => row
                        .reasons
                        .push("final node has no retained decode graph".into()),
                    Some(old) if **old != graph => {
                        return Err(format!(
                            "{}: uncached source replay differs from final analysis graph",
                            key.manifest_key()
                        ))
                    }
                    Some(_) => {}
                }
                // Repeat code-target classification, including negative answers.
                let mut inspected = BTreeSet::new();
                for di in graph.insns() {
                    let ins = &di.insn;
                    if matches!(ins.mnem, "JSR" | "JSL") && ins.mode != Mode::IndirX {
                        let target = if ins.mnem == "JSR" {
                            (ins.addr & 0xFF0000) | (ins.operand & 0xFFFF)
                        } else {
                            ins.operand & 0xFFFFFF
                        };
                        inspected.insert(VariantKey::new(target, ins.m_flag, ins.x_flag));
                    }
                    if let Some(entries) = &ins.dispatch_entries {
                        for &raw in entries {
                            if raw != 0 {
                                inspected.insert(dispatch_target_key(di, raw));
                            }
                        }
                    }
                }
                for edge in &node.demands {
                    if let Some(target) = edge.target {
                        inspected.insert(target);
                    }
                }
                for target in inspected {
                    let _ = target_is_code(target, inputs, rom, mapping);
                }
                let support_summary;
                let effective_node = if program_node {
                    &node
                } else {
                    support_summary =
                        summarize(key, &graph, inputs, rom, mapping, &poisoned, false);
                    &support_summary
                };
                // The analyzer derives exit facts only for program nodes.
                // A proof-only producer that is not code (force_lle, data,
                // outside the image) can never become one, so its fact stays
                // absent; that answer is the recorded code-target test.
                let analyzed = program_node || target_is_code(key, inputs, rom, mapping);
                let framed = framed_exit_graph(&graph, inputs, rom, mapping, max_insns, facts);
                let graph = framed.unwrap_or(graph);
                match replay_equation(&graph, effective_node).filter(|_| analyzed) {
                    Some(eq) => {
                        for &(p, m, x) in eq
                            .dependencies
                            .iter()
                            .chain(eq.noreturn_requirements.iter())
                            .chain(eq.partial_calls.keys())
                        {
                            source_reads::fact("exit", p, m, x);
                        }
                        equations.insert(key, eq);
                    }
                    None if program_node => {
                        direct.insert(key, (graph.clone(), node.clone()));
                    }
                    None => {}
                }
                // Exit analysis may query facts that are not direct CFG edges.
                let _ = analyze_function_exit_mx(&graph, Some(exact));
                let _ = analyze_function_exit_mx_modes_with_sets(&graph, Some(exact), Some(sets));
            }
        }
        // Re-probe every consumed positive OR negative fact. The original
        // discovery's memo/probed sets are deliberately not used here.
        let mut done = BTreeSet::new();
        loop {
            let pending: Vec<_> = source_reads::facts().difference(&done).copied().collect();
            if pending.is_empty() {
                break;
            }
            for fact @ (kind, target, m, x) in pending {
                done.insert(fact);
                if kind == "helper" || kind == "inline" {
                    // A recognized helper need not be a dispatched program
                    // node. Retain its producer as metadata too: changing
                    // the classification can introduce that table row.
                    let target_key = VariantKey::new(target, m, x);
                    if resolve_node(mapping, target_key, &proof_nodes).is_none() {
                        proof_nodes.insert(target_key, proof_node(target_key));
                        pending_nodes.insert(target_key);
                    }
                }
                let probe = catch_unwind(AssertUnwindSafe(|| match kind {
                    "helper" => {
                        let result = classify_dispatch_helper_with_barrier(
                            rom,
                            mapping,
                            target >> 16,
                            target & 0xFFFF,
                            Some(&inputs.mod_hook_barrier),
                        );
                        if result != helpers.get(&target).map(String::as_str) {
                            row.reasons.push(format!(
                                "helper classification replay differs at ${target:06X}"
                            ));
                        }
                        if result.is_some() {
                            let target_key = VariantKey::new(target, m, x);
                            if let Some(dep) = resolve_node(mapping, target_key, &proof_nodes) {
                                row.dependencies.insert(dep);
                            }
                        }
                    }
                    "inline" => {
                        let mut results = BTreeSet::new();
                        let mut hits = 0;
                        for (pm, px) in [(0, 0), (0, 1), (1, 0), (1, 1)] {
                            if let Some(n) = detect_inline_arg_bytes_with_barrier(
                                rom,
                                mapping,
                                target >> 16,
                                target & 0xFFFF,
                                pm,
                                px,
                                Some(&inputs.mod_hook_barrier),
                            ) {
                                if n != 0 {
                                    results.insert(i32::from(n));
                                    hits += 1;
                                }
                            }
                        }
                        let inferred = if hits == 4 && results.len() == 1 {
                            results.first().copied()
                        } else {
                            None
                        };
                        let declared = inputs.inline_skip.get(&target).copied().or_else(|| {
                            mirror_pc24(mapping, target)
                                .and_then(|p| inputs.inline_skip.get(&p).copied())
                        });
                        let published = inline_args.get(&target).copied().or_else(|| {
                            mirror_pc24(mapping, target).and_then(|p| inline_args.get(&p).copied())
                        });
                        if declared.or(inferred) != published {
                            row.reasons
                                .push(format!("inline-argument replay differs at ${target:06X}"));
                        }
                        if published.is_some_and(|n| n != 0) {
                            let target_key = VariantKey::new(target, m, x);
                            if let Some(dep) = resolve_node(mapping, target_key, &proof_nodes) {
                                row.dependencies.insert(dep);
                            }
                        }
                    }
                    "exit" => {
                        let target_key = VariantKey::new(target, m, x);
                        if let Some(dep) = resolve_node(mapping, target_key, &proof_nodes) {
                            row.dependencies.insert(dep);
                        } else {
                            // Absence is a consumed fact too. Re-decode its
                            // producer even when discovery never published a
                            // fact or a reachable program node for it.
                            proof_nodes.insert(target_key, proof_node(target_key));
                            pending_nodes.insert(target_key);
                            row.dependencies.insert(target_key);
                        }
                    }
                    _ => unreachable!("source fact kind"),
                }));
                if probe.is_err() {
                    row.reasons.push(format!(
                        "{kind} proof replay did not complete at ${target:06X}:M{m}X{x}"
                    ));
                }
            }
        }
        row.reads = recording.finish();
        if row.reads.foreign_image {
            row.reasons
                .push("read from an image outside the replay recording".into());
        }
        rows.insert(key, row);
    }
    // Solve again from the final graphs and declared configuration facts,
    // without seeding inferred answers from the preceding fixed point.
    let mut reproduced_exact = inputs.declared_exit_modes.clone();
    let mut reproduced_sets = inputs.declared_exit_sets.clone();
    // Never seed this solver with a direct-exit result obtained using the
    // inferred answers under certification. Nodes without an equation take
    // their direct exit from reproduced callee facts only, so the equations
    // and these exits are iterated to a joint fixed point. Each step only
    // adds facts: a direct exit stays unknown until every tail callee it
    // composes is known. A published fact this does not reproduce retains a
    // named whole-image dependency.
    loop {
        let mut changed = false;
        let solved =
            solve_exit_equation_sccs(mapping, &equations, &reproduced_exact, &reproduced_sets);
        for (key, modes) in solved {
            let tuple = (key.pc24, key.m, key.x);
            if reproduced_exact.contains_key(&tuple) || reproduced_sets.contains_key(&tuple) {
                continue;
            }
            if modes.len() == 1 {
                reproduced_exact.insert(tuple, *modes.first().unwrap());
            } else {
                reproduced_sets.insert(tuple, modes.into_iter().collect());
            }
            changed = true;
        }
        for (key, (graph, node)) in &direct {
            let tuple = (key.pc24, key.m, key.x);
            if reproduced_exact.contains_key(&tuple) || reproduced_sets.contains_key(&tuple) {
                continue;
            }
            if let Some(modes) =
                replay_direct_exit(graph, node, &reproduced_exact, &reproduced_sets)
            {
                if modes.len() == 1 {
                    reproduced_exact.insert(tuple, modes[0]);
                } else {
                    reproduced_sets.insert(tuple, modes);
                }
                changed = true;
            }
        }
        if !changed {
            break;
        }
    }
    for (&key, row) in &mut rows {
        let tuple = (key.pc24, key.m, key.x);
        if reproduced_exact.get(&tuple) != exact.get(&tuple)
            || reproduced_sets.get(&tuple) != sets.get(&tuple)
        {
            row.reasons.push(
                "exit equations from final graphs do not reproduce the published exit fact".into(),
            );
        }
    }
    let mut output = Map::new();
    for (key, mut row) in rows {
        row.reasons.sort();
        row.reasons.dedup();
        output.insert(key.manifest_key(), json!({
            "ranges": row.reads.ranges,
            "bounds": row.reads.bounds,
            "proof_dependencies": row.dependencies.iter().map(|k| k.manifest_key()).collect::<Vec<_>>(),
            "discovery_witness": row.discovery_witness.map(|k| k.manifest_key()),
            "compiled_support": row.compiled_support,
            "support_instructions": row.support_instructions,
            "whole_image": !row.reasons.is_empty(), "reasons": row.reasons,
        }));
    }
    Ok(
        json!({"format_version": 1, "design": "final-state-replay", "image_size": inputs.rom_image_size, "buffer_size": rom.len(), "nodes": output,
            "program_facts": {"mapping": match mapping { RomMapping::ExHiRom(_) => "ExHiRom".to_string(), _ => format!("{mapping:?}") },
                "roots": architectural_entries.iter().map(|k| k.manifest_key()).collect::<Vec<_>>(),
                "ranges": program_reads.ranges, "bounds": program_reads.bounds}}),
    )
}

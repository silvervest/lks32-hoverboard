// Post-analysis export for LKS32MC08x dumps.
// Writes: decompiled.c (all functions), listing.txt (disassembly + data), periph_xrefs.md
// (which functions read/write which peripheral registers), functions.tsv.
// Usage (headless postScript): LksExport.java <output-dir>
//@category LKS32

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.*;

import java.io.File;
import java.io.PrintWriter;
import java.util.*;

public class LksExport extends GhidraScript {

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) throw new IllegalArgumentException("usage: LksExport.java <outdir>");
        File out = new File(args[0]);
        out.mkdirs();

        Listing listing = currentProgram.getListing();
        List<Function> funcs = new ArrayList<>();
        for (Function f : listing.getFunctions(true)) funcs.add(f);

        // functions.tsv
        try (PrintWriter w = new PrintWriter(new File(out, "functions.tsv"), "UTF-8")) {
            w.println("entry\tname\tsize\tcallers\tcallees");
            for (Function f : funcs) {
                w.printf("%s\t%s\t%d\t%d\t%d%n", f.getEntryPoint(), f.getName(), f.getBody().getNumAddresses(),
                        f.getCallingFunctions(monitor).size(), f.getCalledFunctions(monitor).size());
            }
        }

        // decompiled.c
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        int ok = 0;
        try (PrintWriter w = new PrintWriter(new File(out, "decompiled.c"), "UTF-8")) {
            w.println("// Decompiled by Ghidra from " + currentProgram.getName());
            for (Function f : funcs) {
                if (monitor.isCancelled()) break;
                w.println();
                w.println("// ==== " + f.getName() + " @ " + f.getEntryPoint() + " ====");
                DecompileResults r = di.decompileFunction(f, 60, monitor);
                if (r != null && r.decompileCompleted()) {
                    w.println(r.getDecompiledFunction().getC());
                    ok++;
                } else {
                    w.println("// decompile failed: " + (r == null ? "null" : r.getErrorMessage()));
                }
            }
        }
        di.dispose();
        println("decompiled " + ok + "/" + funcs.size() + " functions");

        // listing.txt (initialized blocks only)
        try (PrintWriter w = new PrintWriter(new File(out, "listing.txt"), "UTF-8")) {
            for (MemoryBlock b : currentProgram.getMemory().getBlocks()) {
                if (!b.isInitialized()) continue;
                CodeUnitIterator it = listing.getCodeUnits(b.getStart(), true);
                while (it.hasNext()) {
                    CodeUnit cu = it.next();
                    if (!b.contains(cu.getAddress())) break;
                    Function f = listing.getFunctionAt(cu.getAddress());
                    if (f != null) w.println("\n; ---- " + f.getName() + " ----");
                    Symbol s = currentProgram.getSymbolTable().getPrimarySymbol(cu.getAddress());
                    if (s != null && f == null) w.println(s.getName() + ":");
                    StringBuilder bytes = new StringBuilder();
                    try {
                        for (byte x : cu.getBytes()) bytes.append(String.format("%02x", x));
                    } catch (Exception e) { bytes.append("??"); }
                    if (cu instanceof Data && !((Data) cu).isDefined() && bytes.toString().matches("(ff)+")) continue;
                    w.printf("  %s  %-12s %s%n", cu.getAddress(), bytes, cu.toString());
                }
            }
        }

        // periph_xrefs.md
        SymbolTable st = currentProgram.getSymbolTable();
        ReferenceManager rm = currentProgram.getReferenceManager();
        TreeMap<Address, String> regs = new TreeMap<>();
        for (Symbol s : st.getAllSymbols(true)) {
            Address a = s.getAddress();
            if (!a.isMemoryAddress()) continue;
            long v = a.getOffset();
            if ((v >= 0x40000000L && v < 0x40016000L) || (v >= 0xE000E000L && v < 0xE000F000L)) regs.put(a, s.getName());
        }
        try (PrintWriter w = new PrintWriter(new File(out, "periph_xrefs.md"), "UTF-8")) {
            w.println("# Peripheral register references");
            w.println();
            w.println("| Register | Address | Access | Function (from) |");
            w.println("|---|---|---|---|");
            for (Map.Entry<Address, String> e : regs.entrySet()) {
                for (Reference ref : rm.getReferencesTo(e.getKey())) {
                    Function f = listing.getFunctionContaining(ref.getFromAddress());
                    String type = ref.getReferenceType().isWrite() ? "W" : ref.getReferenceType().isRead() ? "R" : ref.getReferenceType().toString();
                    w.printf("| %s | %s | %s | %s (%s) |%n", e.getValue(), e.getKey(), type,
                            f == null ? "?" : f.getName(), ref.getFromAddress());
                }
            }
        }
        println("export done -> " + out.getAbsolutePath());
    }
}

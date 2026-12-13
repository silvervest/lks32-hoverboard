// Pre-analysis setup for LKS32MC08x raw flash dumps.
// Creates RAM / peripheral / system-control memory blocks, labels every SVD register,
// and builds the Cortex-M0 vector table with named handler functions.
// Usage (headless preScript): LksSetup.java <path-to-LKS32MC08x.svd>
//@category LKS32

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressSpace;
import ghidra.program.model.data.*;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Listing;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.SourceType;

import javax.xml.parsers.DocumentBuilderFactory;
import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.w3c.dom.Node;
import org.w3c.dom.NodeList;

import java.io.File;
import java.util.HashMap;
import java.util.Map;

public class LksSetup extends GhidraScript {

    private static final int VECTOR_COUNT = 16 + 32;

    private long num(String s) {
        s = s.trim().toLowerCase();
        if (s.startsWith("0x")) return Long.parseLong(s.substring(2), 16);
        return Long.parseLong(s);
    }

    private String child(Element e, String tag) {
        for (Node n = e.getFirstChild(); n != null; n = n.getNextSibling()) {
            if (n instanceof Element && ((Element) n).getTagName().equals(tag)) {
                return n.getTextContent().trim();
            }
        }
        return null;
    }

    private MemoryBlock block(String name, long start, long size, boolean write, boolean exec, boolean vol)
            throws Exception {
        Memory mem = currentProgram.getMemory();
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        MemoryBlock b = mem.createUninitializedBlock(name, sp.getAddress(start), size, false);
        b.setRead(true);
        b.setWrite(write);
        b.setExecute(exec);
        b.setVolatile(vol);
        return b;
    }

    private void reg(long addr, String name, int bits) {
        try {
            Address a = toAddr(addr);
            createLabel(a, name, true, SourceType.USER_DEFINED);
            DataType dt = bits == 8 ? ByteDataType.dataType
                    : bits == 16 ? UnsignedShortDataType.dataType : UnsignedIntegerDataType.dataType;
            Listing l = currentProgram.getListing();
            l.clearCodeUnits(a, a.add(dt.getLength() - 1), false);
            l.createData(a, dt);
        } catch (Exception ex) {
            println("label/data failed at " + Long.toHexString(addr) + " " + name + ": " + ex.getMessage());
        }
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) throw new IllegalArgumentException("usage: LksSetup.java <svd>");

        block("RAM", 0x20000000L, 0x2000, true, false, false);
        block("PERIPH", 0x40000000L, 0x16000, true, false, true);
        block("SCS", 0xE000E000L, 0x1000, true, false, true);

        Document doc = DocumentBuilderFactory.newInstance().newDocumentBuilder().parse(new File(args[0]));
        Element dev = doc.getDocumentElement();
        String defSize = child(dev, "size");
        int defaultBits = defSize == null ? 32 : (int) num(defSize);

        Map<Integer, String> irqNames = new HashMap<>();
        NodeList periphs = dev.getElementsByTagName("peripheral");
        int regCount = 0;
        for (int i = 0; i < periphs.getLength(); i++) {
            Element p = (Element) periphs.item(i);
            String pname = child(p, "name");
            long base = num(child(p, "baseAddress"));
            NodeList ints = p.getElementsByTagName("interrupt");
            for (int k = 0; k < ints.getLength(); k++) {
                Element in = (Element) ints.item(k);
                irqNames.put((int) num(child(in, "value")), child(in, "name"));
            }
            NodeList regs = p.getElementsByTagName("register");
            for (int k = 0; k < regs.getLength(); k++) {
                Element r = (Element) regs.item(k);
                String rname = child(r, "name");
                long off = num(child(r, "addressOffset"));
                String sz = child(r, "size");
                int bits = sz == null ? defaultBits : (int) num(sz);
                String dim = child(r, "dim");
                if (dim != null) {
                    long inc = num(child(r, "dimIncrement"));
                    for (int d = 0; d < num(dim); d++) {
                        reg(base + off + d * inc, pname + "_" + rname.replace("[%s]", "" + d).replace("%s", "" + d), bits);
                        regCount++;
                    }
                } else {
                    reg(base + off, pname + "_" + rname, bits);
                    regCount++;
                }
            }
        }
        println("labelled " + regCount + " SVD registers");

        // Cortex-M0 core registers
        long[][] core = {
            {0xE000E010L}, {0xE000E014L}, {0xE000E018L}, {0xE000E01CL},
            {0xE000E100L}, {0xE000E180L}, {0xE000E200L}, {0xE000E280L},
            {0xE000ED00L}, {0xE000ED04L}, {0xE000ED08L}, {0xE000ED0CL}, {0xE000ED10L},
            {0xE000ED14L}, {0xE000ED1CL}, {0xE000ED20L}};
        String[] coreNames = {
            "SysTick_CTRL", "SysTick_LOAD", "SysTick_VAL", "SysTick_CALIB",
            "NVIC_ISER", "NVIC_ICER", "NVIC_ISPR", "NVIC_ICPR",
            "SCB_CPUID", "SCB_ICSR", "SCB_VTOR", "SCB_AIRCR", "SCB_SCR",
            "SCB_CCR", "SCB_SHPR2", "SCB_SHPR3"};
        for (int i = 0; i < core.length; i++) reg(core[i][0], coreNames[i], 32);
        for (int i = 0; i < 8; i++) reg(0xE000E400L + 4 * i, "NVIC_IPR" + i, 32);

        // Vector table
        String[] sys = {"__initial_sp", "Reset_Handler", "NMI_Handler", "HardFault_Handler",
            null, null, null, null, null, null, null, "SVC_Handler", null, null, "PendSV_Handler", "SysTick_Handler"};
        Listing l = currentProgram.getListing();
        Map<Long, String> named = new HashMap<>();
        for (int v = 0; v < VECTOR_COUNT; v++) {
            Address slot = toAddr(4L * v);
            l.clearCodeUnits(slot, slot.add(3), false);
            l.createData(slot, Pointer32DataType.dataType);
            long val = currentProgram.getMemory().getInt(slot) & 0xFFFFFFFFL;
            String name = v < 16 ? sys[v] : (irqNames.containsKey(v - 16) ? irqNames.get(v - 16) + "_IRQHandler" : "IRQ" + (v - 16) + "_Handler");
            if (name == null) name = "Reserved" + v;
            createLabel(slot, "vec_" + name, true, SourceType.USER_DEFINED);
            if (v == 0 || val == 0 || val == 0xFFFFFFFFL || (val & 1) == 0 || val >= 0x8000) continue;
            long target = val - 1;
            Address t = toAddr(target);
            disassemble(t);
            Function f = getFunctionAt(t);
            if (f == null) f = createFunction(t, name);
            if (f != null && !named.containsKey(target)) {
                f.setName(name, SourceType.USER_DEFINED);
                named.put(target, name);
            } else if (f != null) {
                // Shared default handler: keep the first name, add the others as plain labels.
                createLabel(t, name, false, SourceType.USER_DEFINED);
                if (!named.get(target).startsWith("Shared_")) {
                    f.setName("Shared_" + named.get(target), SourceType.USER_DEFINED);
                    named.put(target, "Shared_" + named.get(target));
                }
            }
        }
        println("vector table done; " + named.size() + " distinct handler targets");
    }
}

// Local compatibility build for the September 2026 Waydroid development image.
// The source of record is ../refresh-back-bounds.patch. R8 inlined the getter.
import java.io.File;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.List;
import com.android.tools.smali.dexlib2.DexFileFactory;
import com.android.tools.smali.dexlib2.Opcodes;
import com.android.tools.smali.dexlib2.builder.MutableMethodImplementation;
import com.android.tools.smali.dexlib2.builder.instruction.*;
import com.android.tools.smali.dexlib2.iface.ClassDef;
import com.android.tools.smali.dexlib2.iface.Method;
import com.android.tools.smali.dexlib2.immutable.*;
import com.android.tools.smali.dexlib2.immutable.reference.*;
import com.android.tools.smali.dexlib2.writer.pool.DexPool;
import static com.android.tools.smali.dexlib2.Opcode.*;

public final class RefreshBack {
    private static final String NAV = "Lcom/android/systemui/navigationbar/";
    private static final String CTRL = NAV + "NavigationBarController;";
    private static final String HELPER = NAV + "NavBarHelper;";
    private static final String HANDLER = NAV + "gestural/EdgeBackGestureHandler;";
    private static final String BARS = "Landroid/util/SparseArray;";
    private static final String CONTEXT = "Landroid/content/Context;";
    private static final String CONFIG = "Landroid/content/res/Configuration;";

    private static Method refresh(Method method) {
        var code = new MutableMethodImplementation(method.getImplementation());
        if (code.getRegisterCount() != 10 || !code.getTryBlocks().isEmpty())
            throw new IllegalStateException("unexpected controller frame");
        // v8 = this, v9 = newConfig. Preserve v3 (loop counter) and v4.
        // The ordinary branch skips this block. Back edges of the recreation
        // loop must keep targeting the original loop header, not this block.
        var loop = code.newLabelForAddress(0x5c);
        int at = loop.getLocation().getIndex();
        if (code.getInstructions().get(at - 1).getOpcode() != IF_EQZ ||
            code.getInstructions().get(at).getOpcode() != IGET_OBJECT)
            throw new IllegalStateException("unexpected recreation branch");
        code.addInstruction(at++, new BuilderInstruction22c(IGET_OBJECT, 0, 8,
            new ImmutableFieldReference(CTRL, "mNavigationBars", BARS)));
        code.addInstruction(at++, new BuilderInstruction22c(IGET_OBJECT, 2, 8,
            new ImmutableFieldReference(CTRL, "mContext", CONTEXT)));
        code.addInstruction(at++, new BuilderInstruction35c(INVOKE_VIRTUAL, 1, 2, 0, 0, 0, 0,
            new ImmutableMethodReference(CONTEXT, "getDisplayId", List.of(), "I")));
        code.addInstruction(at++, new BuilderInstruction11x(MOVE_RESULT, 2));
        code.addInstruction(at++, new BuilderInstruction35c(INVOKE_VIRTUAL, 2, 0, 2, 0, 0, 0,
            new ImmutableMethodReference(BARS, "contains", List.of("I"), "Z")));
        code.addInstruction(at++, new BuilderInstruction11x(MOVE_RESULT, 0));
        code.addInstruction(at++, new BuilderInstruction21t(IF_EQZ, 0, loop));
        code.addInstruction(at++, new BuilderInstruction22c(IGET_OBJECT, 0, 8,
            new ImmutableFieldReference(CTRL, "mNavBarHelper", HELPER)));
        code.addInstruction(at++, new BuilderInstruction22c(IGET_OBJECT, 0, 0,
            new ImmutableFieldReference(HELPER, "mEdgeBackGestureHandler", HANDLER)));
        code.addInstruction(at, new BuilderInstruction35c(INVOKE_VIRTUAL, 2, 0, 9, 0, 0, 0,
            new ImmutableMethodReference(HANDLER, "onConfigurationChanged", List.of(CONFIG), "V")));
        return new ImmutableMethod(CTRL, method.getName(), method.getParameters(), "V",
            method.getAccessFlags(), method.getAnnotations(), method.getHiddenApiRestrictions(), code);
    }

    public static void main(String[] args) throws Exception {
        File src = new File(args[0]);
        String hash = HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256")
            .digest(Files.readAllBytes(src.toPath())));
        if (!hash.equals("3678193389ba778528132df868e067163f784035df0672696b72ee1feb3c93bf"))
            throw new IllegalArgumentException("unsupported System UI DEX");
        var input = DexFileFactory.loadDexFile(src, Opcodes.forApi(33));
        var pool = new DexPool(input.getOpcodes());
        // Preserve the R8 marker as well as referenced strings so IDs are stable.
        input.getStringSection().forEach(pool.stringSection::intern);
        int changed = 0;
        for (ClassDef cls : input.getClasses()) {
            if (CTRL.equals(cls.getType())) {
                var methods = new ArrayList<Method>();
                for (Method m : cls.getVirtualMethods()) {
                    if ("onConfigChanged".equals(m.getName()) &&
                        m.getParameterTypes().equals(List.of(CONFIG)) && "V".equals(m.getReturnType())) {
                        m = refresh(m);
                        changed++;
                    }
                    methods.add(m);
                }
                cls = new ImmutableClassDef(CTRL, cls.getAccessFlags(), cls.getSuperclass(),
                    cls.getInterfaces(), cls.getSourceFile(), cls.getAnnotations(),
                    cls.getStaticFields(), cls.getInstanceFields(), cls.getDirectMethods(), methods);
            }
            pool.internClass(cls);
        }
        if (changed != 1) throw new IllegalStateException("expected one callback");
        pool.writeTo(new com.android.tools.smali.dexlib2.writer.io.FileDataStore(new File(args[1])));
    }
}

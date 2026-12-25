import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;

/** One response from the owner-selected host device, via stdin only. */
public final class BatteryCheck {
    static int read(InputStream input) throws IOException {
        byte[] data = new byte[10];
        int length = 0;
        for (int b; (b = input.read()) != -1;) {
            if (length == data.length) return -1;
            data[length++] = (byte) b;
        }
        String line = new String(data, 0, length, StandardCharsets.US_ASCII);
        if (!line.matches("BAT1 (0|[1-9][0-9]?|100)\\n")) return -1;
        return Integer.parseInt(line.substring(5, length - 1));
    }

    public static void main(String[] args) throws IOException {
        int level = read(System.in);
        System.out.println(level < 0 ? "unavailable" : "battery=" + level);
    }
}

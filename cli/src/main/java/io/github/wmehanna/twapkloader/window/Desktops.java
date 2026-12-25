package io.github.wmehanna.twapkloader.window;

import java.awt.Desktop;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.util.Locale;
import java.util.concurrent.TimeUnit;

/** What macOS, Windows and Linux each do in their own way. */
final class Desktops {
    private static final String OS = System.getProperty("os.name").toLowerCase(Locale.ROOT);
    static final boolean IS_WINDOWS = OS.startsWith("windows");
    private static final boolean IS_MAC = OS.startsWith("mac");
    private static final int PATIENCE_SECONDS = 2;

    private Desktops() {
    }

    static boolean isDark() {
        if (IS_MAC) {
            return ask("defaults", "read", "-g", "AppleInterfaceStyle").contains("Dark");
        }
        if (IS_WINDOWS) {
            return ask("reg", "query", "HKCU\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                    "/v", "AppsUseLightTheme").contains("0x0");
        }
        return ask("gsettings", "get", "org.gnome.desktop.interface", "color-scheme").contains("dark");
    }

    /** Opens the folder, with the file selected where the system can do that. */
    static void showInFolder(Path file) throws IOException {
        if (!Files.exists(file)) {
            throw new NoSuchFileException(file.toString());
        }
        if (IS_WINDOWS) {
            // Without the quotes, a comma in the path would end it.
            new ProcessBuilder("explorer.exe", "/select,", '"' + file.toString() + '"').start();
        } else if (Desktop.isDesktopSupported() && Desktop.getDesktop().isSupported(Desktop.Action.BROWSE_FILE_DIR)) {
            Desktop.getDesktop().browseFileDirectory(file.toFile());
        } else {
            new ProcessBuilder("xdg-open", file.getParent().toString()).start();
        }
    }

    /** The answer of a system command, or nothing when this system doesn't have it. */
    private static String ask(String... command) {
        try {
            Process process = new ProcessBuilder(command).redirectErrorStream(true).start();
            process.getOutputStream().close();
            if (!process.waitFor(PATIENCE_SECONDS, TimeUnit.SECONDS)) {
                process.destroy();
                return "";
            }
            return new String(process.getInputStream().readAllBytes(), StandardCharsets.UTF_8);
        } catch (IOException e) {
            return "";
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            return "";
        }
    }
}

package io.github.wmehanna.twapkloader.core;

import java.io.IOException;

/** The file is readable, but it is not a copy of the game that can run on Android. */
public final class UnusableCopyException extends IOException {
    public enum Reason { NOT_IPA, NOT_TINY_WINGS, NOT_ARM64, ENCRYPTED, OTHER_VERSION }

    private final Reason reason;

    UnusableCopyException(Reason reason) {
        super(reason.name());
        this.reason = reason;
    }

    public Reason reason() {
        return reason;
    }
}

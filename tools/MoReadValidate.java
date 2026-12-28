// Runs in a fresh AppContainer, with one read-only input handle.
// Use veraPDF directly so the CLI cannot load or write user preferences.
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.LinkedHashSet;
import org.verapdf.io.SeekableInputStream;
import org.verapdf.gf.foundry.VeraGreenfieldFoundryProvider;
import org.verapdf.pdfa.Foundries;
import org.verapdf.pdfa.flavours.PDFAFlavour;

public final class MoReadValidate {
    public static void main(String[] args) throws Exception {
        VeraGreenfieldFoundryProvider.initialise();
        var factory = Foundries.defaultInstance();
        String profile = args.length == 0 ? "1b" : args[0];
        var flavour = switch (profile) {
            case "1a" -> PDFAFlavour.PDFA_1_A;
            case "1b" -> PDFAFlavour.PDFA_1_B;
            case "2a" -> PDFAFlavour.PDFA_2_A;
            case "2b" -> PDFAFlavour.PDFA_2_B;
            case "2u" -> PDFAFlavour.PDFA_2_U;
            case "3a" -> PDFAFlavour.PDFA_3_A;
            case "3b" -> PDFAFlavour.PDFA_3_B;
            case "3u" -> PDFAFlavour.PDFA_3_U;
            case "4" -> PDFAFlavour.PDFA_4;
            case "4e" -> PDFAFlavour.PDFA_4_E;
            case "4f" -> PDFAFlavour.PDFA_4_F;
            case "ua1" -> PDFAFlavour.PDFUA_1;
            case "ua2" -> PDFAFlavour.PDFUA_2;
            default -> throw new IllegalArgumentException("Unsupported validation profile");
        };
        String verdict;
        // Spool only in the OS-provided, per-session package scratch area.
        // A seekable file also avoids buffering a complete scan in the Java heap.
        var source = Files.createTempFile("document-", ".pdf");
        try {
            Files.copy(System.in, source, StandardCopyOption.REPLACE_EXISTING);
            SeekableInputStream.setMaxBufferSize(512 * 1024);
            try (var parser = factory.createParser(source.toFile(), flavour);
                 var validator = factory.createValidator(flavour, false)) {
                var report = validator.validate(parser);
                if (report.getPDFAFlavour() != flavour || report.getTotalAssertions() < 1 ||
                    !"normal".equalsIgnoreCase(report.getJobEndStatus().toString())) {
                    throw new IllegalStateException("Incomplete validation " + report.getJobEndStatus());
                }
                if (report.isCompliant() && report.getFailedChecks().isEmpty()) {
                    verdict = "PASS";
                } else {
                    var clauses = new LinkedHashSet<String>();
                    for (var assertion : report.getTestAssertions()) {
                        if (!"failed".equalsIgnoreCase(assertion.getStatus().toString())) continue;
                        var clause = assertion.getRuleId().getClause();
                        if (clause.matches("[0-9.]{1,20}")) clauses.add(clause);
                        if (clauses.size() == 6) break;
                    }
                    verdict = "FAIL " + String.join(",", clauses);
                }
            }
        } finally {
            Files.deleteIfExists(source);
        }
        System.out.println("MOREAD/1 " + profile + " " + verdict);
    }
}

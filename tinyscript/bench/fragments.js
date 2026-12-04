export function main() {
    let report = "";
    let header = "";
    for (let i = 0; i < 2048; i++) {
        report += "ready\n";
        if (i === 31) { header = report; }
    }
    const summary = header + "end";
    return report.length + header.length + summary.length;
}

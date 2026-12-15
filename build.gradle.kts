import org.gradle.api.tasks.Exec

// The paired consumer compiles against the current API and remaining host-only types.
// This is a validation dependency; the product never embeds or depends on Extra.
val compileArchitectureConsumer =
    tasks.register<Exec>("compileArchitectureConsumer") {
        dependsOn(
            ":version:1.21.1-neoforge:publishRenderApiPublicationToMavenLocal",
            ":version:1.21.1-neoforge:publishMavenJavaPublicationToMavenLocal",
            ":version:1.21.1-neoforge:publishProbeDevelopmentPublicationToMavenLocal",
        )
        workingDir(layout.projectDirectory.dir("../Radiance-Extra"))
        if (System.getProperty("os.name").lowercase().contains("windows")) {
            commandLine(
                "cmd",
                "/d",
                "/c",
                "gradlew.bat",
                ":version:1.21.1-neoforge:compileJava",
                ":version:1.21.1-neoforge:compileProbeJava",
                ":version:1.21.1-neoforge:compileTestJava",
                ":version:1.21.1-neoforge:verifyPublicAdapters",
                "--offline",
            )
        } else {
            commandLine(
                "sh",
                "gradlew",
                ":version:1.21.1-neoforge:compileJava",
                ":version:1.21.1-neoforge:compileProbeJava",
                ":version:1.21.1-neoforge:compileTestJava",
                ":version:1.21.1-neoforge:verifyPublicAdapters",
                "--offline",
            )
        }
    }

val verifyFoundation =
    tasks.register<Exec>("verifyFoundation") {
        group = "verification"
        dependsOn(
            compileArchitectureConsumer,
            ":version:1.21.1-neoforge:compileTestJava",
            ":version:1.21.1-neoforge:compileProbeJava",
            ":version:1.21.1-neoforge:compileBootstrapTestJava",
        )
        commandLine(
            "python",
            "-B",
            "-X",
            "utf8",
            "components/render_diagnostics/benchmark/verify_foundation.py",
        )
    }

tasks.named("check") { dependsOn(verifyFoundation) }

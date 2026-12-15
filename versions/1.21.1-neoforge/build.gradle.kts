import groovy.json.JsonOutput
import io.github.recrivenvi.conventions.configuration.RepositoryConfiguration
import io.github.recrivenvi.conventions.platform.TargetExtension
import java.io.OutputStream
import java.security.DigestOutputStream
import java.security.MessageDigest
import java.util.zip.ZipFile
import org.gradle.api.artifacts.component.ProjectComponentIdentifier
import org.gradle.api.attributes.Category
import org.gradle.api.attributes.LibraryElements
import org.gradle.api.attributes.Usage
import org.gradle.api.tasks.JavaExec
import org.gradle.api.tasks.SourceSetContainer
import org.gradle.api.tasks.Sync
import org.gradle.api.tasks.bundling.Jar
import org.gradle.api.tasks.compile.JavaCompile
import org.gradle.api.tasks.testing.Test
import org.gradle.language.jvm.tasks.ProcessResources

plugins {
    id("net.neoforged.moddev")
    `maven-publish`
}

val facts = extensions.getByType<TargetExtension>()
val instanceConfiguration = gradle.extensions.getByType<RepositoryConfiguration>()
val manualClientProfile =
    instanceConfiguration.launchSettings(facts.name, instanceConfiguration.instance("client"))
val automaticValidation = instanceConfiguration.validation("smoke-render_diagnostics")
val automaticClientProfile =
    instanceConfiguration.launchSettings(
        automaticValidation,
        facts.name,
        automaticValidation.roles().first { it.id() == "client" },
    )
val sources = extensions.getByType<SourceSetContainer>()
val main = sources.named("main").get()
val probe = sources.named("probe").get()
val bootstrapResources = layout.buildDirectory.dir("generated/bootstrapResources")
val bootstrap =
    sources.create("bootstrap") {
        resources.srcDir(bootstrapResources)
        compileClasspath += configurations.getByName("compileClasspath")
        runtimeClasspath += configurations.getByName("runtimeClasspath")
    }
val bootstrapTests =
    sources.create("bootstrapTest") {
        compileClasspath += bootstrap.output + bootstrap.compileClasspath
        runtimeClasspath += output + compileClasspath + bootstrap.runtimeClasspath
    }
val probeTests =
    sources.create("probeTest") {
        compileClasspath += probe.output + probe.compileClasspath
        runtimeClasspath +=
            output + compileClasspath + probe.runtimeClasspath + bootstrap.output.classesDirs
    }
val packaged =
    sources.create("packagedLaunch") {
        java.setSrcDirs(emptyList<String>())
        resources.setSrcDirs(emptyList<String>())
        compileClasspath += configurations.getByName("compileClasspath")
        runtimeClasspath += configurations.getByName("runtimeClasspath")
    }

main.compileClasspath += bootstrap.output.classesDirs

sources.named("test") {
    compileClasspath += main.compileClasspath
    runtimeClasspath += main.runtimeClasspath + bootstrap.output.classesDirs
}

configurations.named("bootstrapImplementation") {
    extendsFrom(configurations.getByName("implementation"))
}

configurations.named("bootstrapTestImplementation") {
    extendsFrom(configurations.getByName("testImplementation"))
}

configurations.named("bootstrapTestRuntimeOnly") {
    extendsFrom(configurations.getByName("testRuntimeOnly"))
}

configurations.named("probeTestImplementation") {
    extendsFrom(configurations.getByName("testImplementation"))
}

configurations.named("probeTestRuntimeOnly") {
    extendsFrom(configurations.getByName("testRuntimeOnly"))
}

val products = configurations.getByName("productComponents")
val contractClasses = "com/radiance/render/contract/**"
val contractProducts =
    products.incoming
        .artifactView {
            componentFilter { it is ProjectComponentIdentifier && it.projectName == "render_api" }
        }
        .files
val nativeProducts = products.minus(contractProducts)
val diagnosticNative =
    configurations.create("diagnosticNativeArtifacts") {
        isCanBeConsumed = false
        isCanBeResolved = true
        isTransitive = false
        attributes {
            attribute(Usage.USAGE_ATTRIBUTE, objects.named(Usage.JAVA_RUNTIME))
            attribute(Category.CATEGORY_ATTRIBUTE, objects.named(Category.LIBRARY))
            attribute(
                LibraryElements.LIBRARY_ELEMENTS_ATTRIBUTE,
                objects.named(LibraryElements.JAR),
            )
        }
    }

repositories {
    mavenCentral()
    maven("https://api.modrinth.com/maven") { content { includeGroup("maven.modrinth") } }
}

dependencies {
    implementation(libs.snakeyaml)
    add("jarJar", libs.snakeyaml)
    testImplementation(platform(libs.junit.bom))
    testImplementation(libs.junit.jupiter)
    testRuntimeOnly(libs.junit.launcher)
    add("probeImplementation", "components:render_diagnostics")
    add(diagnosticNative.name, "components:render_diagnostics")
}

// A component's custom JAR resources are not part of Gradle's exploded runtime variant.
// Place the collector in the probe's module so module-local resource lookup can find it.
tasks.named<ProcessResources>(probe.processResourcesTaskName) {
    dependsOn(diagnosticNative)
    from(provider { diagnosticNative.map { zipTree(it) } }) { include("META-INF/natives/**") }
}

// Index the component archives directly. Only processBootstrapResources expands the native payload.
val generateBootstrapRuntimeIndex =
    tasks.register("generateBootstrapRuntimeIndex") {
        inputs.files(nativeProducts)
        val output = bootstrapResources.map { it.file("META-INF/radiance/runtime.index") }
        outputs.file(output)
        doLast {
            val entries = sortedMapOf<String, String>()
            for (artifact in nativeProducts) {
                ZipFile(artifact).use { archive ->
                    for (entry in archive.entries()) {
                        if (entry.isDirectory || entry.name == "META-INF/MANIFEST.MF") continue
                        check(!entry.name.endsWith(".class")) {
                            "Java class in native runtime: $entry"
                        }
                        val digest = MessageDigest.getInstance("SHA-256")
                        archive.getInputStream(entry).use { input ->
                            input.copyTo(
                                DigestOutputStream(OutputStream.nullOutputStream(), digest),
                            )
                        }
                        val hash = digest.digest().joinToString("") { b -> "%02x".format(b) }
                        check(entries.put(entry.name, hash) == null) {
                            "Duplicate runtime entry: $entry"
                        }
                    }
                }
            }
            check(entries.isNotEmpty())
            output.get().asFile.apply {
                parentFile.mkdirs()
                writeText(
                    entries.entries.joinToString("\n", postfix = "\n") { (name, hash) ->
                        "$hash  $name"
                    },
                )
            }
        }
    }

tasks.named<ProcessResources>("processBootstrapResources") {
    dependsOn(generateBootstrapRuntimeIndex)
    from(provider { nativeProducts.map { zipTree(it) } }) { exclude("META-INF/MANIFEST.MF") }
}

val jniOutput = layout.buildDirectory.dir("generated/jni")
val generateJniHeaders =
    tasks.register<JavaCompile>("generateJniHeaders") {
        source(main.allJava)
        classpath = main.compileClasspath
        destinationDirectory.set(layout.buildDirectory.dir("classes/jniHeaderGeneration"))
        options.headerOutputDirectory.set(jniOutput)
        options.isIncremental = false
        options.compilerArgs.addAll(listOf("-proc:none", "-Xmaxerrs", "1000"))
        doLast {
            // Committed generated headers follow repository LF rules on every host.
            jniOutput
                .get()
                .asFile
                .listFiles { f -> f.extension == "h" }
                ?.forEach { header ->
                    header.writeText(header.readText().replace("\r\n", "\n"), Charsets.UTF_8)
                }
        }
    }
val verifyJniHeaders =
    tasks.register("verifyJniHeaders") {
        dependsOn(generateJniHeaders)
        val committed = rootProject.layout.projectDirectory.dir("components/native_renderer/jni")
        inputs.dir(jniOutput)
        inputs.dir(committed)
        doLast {
            val generated =
                jniOutput
                    .get()
                    .asFile
                    .listFiles { f -> f.extension == "h" }!!
                    .associateBy { it.name }
            val saved =
                committed.asFile.listFiles { f -> f.extension == "h" }!!.associateBy { it.name }
            check(generated.keys == saved.keys) {
                "JNI header set differs: generated=${generated.keys}, committed=${saved.keys}"
            }
            for ((name, file) in generated) check(
                file.readBytes().contentEquals(saved.getValue(name).readBytes()),
            ) {
                "Regenerate and review JNI header: $name"
            }
        }
    }
val gameJar =
    tasks.named<Jar>("jar") {
        destinationDirectory.set(layout.buildDirectory.dir("intermediates/radiance-game"))
        archiveFileName.set("Radiance-${version}.jar")
        // Pure contracts belong to SERVICE. Both Radiance and its GAME consumers
        // must resolve the same types, including during the early window handoff.
        exclude(
            contractClasses,
            "core.dll",
            "core.lib",
            "libcore.so",
            "libxess*.dll",
            "XESS_LICENCE.txt",
            "shaders/**",
            "dlss/**",
            "fsr/**",
        )
    }
val metadataDirectory = layout.buildDirectory.dir("generated/bootstrapMetadata")
val generateEmbeddedGameMetadata =
    tasks.register("generateEmbeddedGameMetadata") {
        dependsOn(gameJar)
        inputs.file(gameJar.flatMap { it.archiveFile })
        outputs.dir(metadataDirectory)
        doLast {
            val game = gameJar.get().archiveFile.get().asFile
            val directory = metadataDirectory.get().asFile.apply { mkdirs() }
            val hash =
                MessageDigest.getInstance("SHA-256").digest(game.readBytes()).joinToString("") {
                    "%02x".format(it)
                }
            directory.resolve("game.sha256").writeText("$hash\n", Charsets.US_ASCII)
            directory
                .resolve("game.path")
                .writeText("META-INF/radiance/${game.name}\n", Charsets.US_ASCII)
        }
    }
val launcherDirectory = layout.buildDirectory.dir("generated/launcherMetadata")
val mod =
    listOf(
            "id",
            "name",
            "version",
            "description",
            "authors",
            "license",
            "homepage",
            "issues",
            "logo",
        )
        .associateWith { facts.fact("mod_$it") }
val minecraftVersion = facts.fact("minecraft_version")
val generateLauncherMetadata =
    tasks.register("generateLauncherMetadata") {
        inputs.properties(mod)
        outputs.dir(launcherDirectory)
        doLast {
            val info =
                listOf(
                    mapOf(
                        "modid" to mod["id"],
                        "name" to mod["name"],
                        "version" to mod["version"],
                        "description" to mod["description"],
                        "authorList" to mod.getValue("authors").split(",").map { it.trim() },
                        "url" to mod["homepage"],
                        "issueTrackerURL" to mod["issues"],
                        "license" to mod["license"],
                        "logoFile" to mod["logo"],
                        "mcversion" to minecraftVersion,
                    ),
                )
            launcherDirectory.get().file("mcmod.info").asFile.apply {
                parentFile.mkdirs()
                writeText(JsonOutput.prettyPrint(JsonOutput.toJson(info)) + "\n")
            }
        }
    }
val distributedJar =
    tasks.register<Jar>("distributedJar") {
        dependsOn(generateEmbeddedGameMetadata, generateLauncherMetadata, contractProducts)
        from(provider { contractProducts.map { zipTree(it) } }) { include(contractClasses) }
        includeEmptyDirs = false
        from(bootstrap.output)
        from(launcherDirectory)
        from("src/main/resources") { include(mod.getValue("logo")) }
        from(gameJar.flatMap { it.archiveFile }) { into("META-INF/radiance") }
        from(metadataDirectory) { into("META-INF/radiance") }
        from(rootProject.files("LICENSE", "NOTICE")) { into("META-INF") }
        from(rootProject.file("licenses")) { into("META-INF/licenses") }
        manifest.attributes(
            mapOf(
                "Automatic-Module-Name" to "com.radiance.bootstrap",
                "Implementation-Title" to mod["name"],
                "Implementation-Version" to version,
            ),
        )
        duplicatesStrategy = DuplicatesStrategy.FAIL
        destinationDirectory.set(layout.buildDirectory.dir("libs"))
        archiveFileName.set("${mod.getValue("id")}-${facts.name}-${version}.jar")
    }

tasks.named("assemble") { dependsOn(distributedJar) }

java.withSourcesJar()

tasks.named<Jar>("sourcesJar") {
    from(bootstrap.allJava)
    from("src/bootstrap/resources")
}

val officialReference =
    tasks.register<JavaCompile>("compileOfficialGlReference") {
        source(
            rootProject.fileTree(
                "components/render_diagnostics/fixtures/official_gl_reference/java",
            ),
        )
        classpath = bootstrapTests.compileClasspath
        destinationDirectory.set(layout.buildDirectory.dir("classes/officialGlReference"))
    }

bootstrapTests.compileClasspath += files(officialReference.flatMap { it.destinationDirectory })

bootstrapTests.runtimeClasspath += files(officialReference.flatMap { it.destinationDirectory })

// The reference fixture depends only on the loader; avoid a self-dependency on its own output.
officialReference.configure { classpath = bootstrap.output + bootstrap.compileClasspath }

val bootstrapTest =
    tasks.register<Test>("bootstrapTest") {
        dependsOn(distributedJar)
        testClassesDirs = bootstrapTests.output.classesDirs
        classpath = bootstrapTests.runtimeClasspath
        useJUnitPlatform()
        jvmArgs(
            "--add-opens=java.base/java.lang.invoke=ALL-UNNAMED",
            "--add-opens=java.base/java.util.jar=ALL-UNNAMED",
        )
        systemProperty(
            "radiance.test.distribution",
            distributedJar.get().archiveFile.get().asFile.absolutePath,
        )
        systemProperty("radiance.test.neoforge", facts.fact("loader_version"))
        systemProperty("radiance.test.neoforgeRange", "[${facts.fact("loader_minimum")},)")
    }
val probeTest =
    tasks.register<Test>("probeTest") {
        testClassesDirs = probeTests.output.classesDirs
        classpath = probeTests.runtimeClasspath
        useJUnitPlatform()
        val directory = layout.buildDirectory.dir("test-runtime/probeTest").get().asFile
        workingDir(directory)
        doFirst { directory.mkdirs() }
    }

tasks.withType<Test>().configureEach { useJUnitPlatform() }

tasks.named<Test>("test") {
    exclude("**/LineJniContractTest.class")
    systemProperty(
        "radiance.test.nativeRuntime",
        rootProject.layout.projectDirectory
            .dir("components/native_renderer/build/runtime")
            .asFile
            .absolutePath,
    )
}

// Loading the real DLL changes process-global JNI availability. Keep it out of the
// contract-test JVM that deliberately exercises an uninitialized/unloaded backend.
val lineJniTest =
    tasks.register<Test>("lineJniTest") {
        testClassesDirs = sources.getByName("test").output.classesDirs
        classpath = sources.getByName("test").runtimeClasspath
        include("**/LineJniContractTest.class")
        systemProperty(
            "radiance.test.nativeRuntime",
            rootProject.layout.projectDirectory
                .dir("components/native_renderer/build/runtime")
                .asFile
                .absolutePath,
        )
        useJUnitPlatform()
    }

tasks.named("check") { dependsOn(lineJniTest) }

// Keep the remaining host integrations off the public compilation path. A nested type
// always travels with its owner, including anonymous classes emitted by javac.
fun isRenderApi(path: String): Boolean {
    if (!path.startsWith("com/radiance/api/") || !path.endsWith(".class")) return false
    if (path.startsWith("com/radiance/api/render/internal/")) return false
    return when (path.substringAfterLast('/').substringBefore('$').removeSuffix(".class")) {
        "BlockEntityPublications",
        "EntityResidentTracker",
        "RasterDraws" -> false
        else -> true
    }
}

val renderHostJar =
    tasks.register<Jar>("renderHostJar") {
        archiveClassifier.set("host")
        destinationDirectory.set(layout.buildDirectory.dir("intermediates/render-host"))
        includeEmptyDirs = false
        from(main.output.classesDirs) { exclude { !it.isDirectory && isRenderApi(it.path) } }
    }

val renderApiJar =
    tasks.register<Jar>("renderApiJar") {
        dependsOn(contractProducts)
        archiveBaseName.set("radiance-api")
        destinationDirectory.set(layout.buildDirectory.dir("intermediates/render-api"))
        duplicatesStrategy = DuplicatesStrategy.FAIL
        includeEmptyDirs = false
        from(provider { contractProducts.map { zipTree(it) } }) { include(contractClasses) }
        from(main.output.classesDirs) { exclude { !it.isDirectory && !isRenderApi(it.path) } }
    }

val verifyDistributedJar =
    tasks.register("verifyDistributedJar") {
        dependsOn(distributedJar, renderApiJar, renderHostJar)
        inputs.file(renderHostJar.flatMap { it.archiveFile })
        inputs.file(distributedJar.flatMap { it.archiveFile })
        inputs.file(renderApiJar.flatMap { it.archiveFile })
        doLast {
            ZipFile(distributedJar.get().archiveFile.get().asFile).use { outer ->
                ZipFile(renderApiJar.get().archiveFile.get().asFile).use { api ->
                    ZipFile(gameJar.get().archiveFile.get().asFile).use { game ->
                        val classes =
                            api.entries()
                                .asSequence()
                                .filter { it.name.endsWith(".class") }
                                .toList()
                        check(
                            classes.any {
                                it.name == "com/radiance/render/contract/RenderAbi.class"
                            },
                        )
                        val names = classes.mapTo(mutableSetOf()) { it.name }
                        check("com/radiance/api/render/WorldScene.class" in names)
                        check("com/radiance/api/render/SourceIntegration.class" in names)
                        check(
                            names.all {
                                it.startsWith("com/radiance/render/contract/") || isRenderApi(it)
                            },
                        )
                        ZipFile(renderHostJar.get().archiveFile.get().asFile).use { host ->
                            check(host.getEntry("META-INF/accesstransformer.cfg") == null)
                            for (entry in
                                game.entries().asSequence().filter { it.name.endsWith(".class") }) {
                                check(
                                    (entry.name in names) xor (host.getEntry(entry.name) != null),
                                ) {
                                    "GAME class must belong to exactly one development artifact: $entry"
                                }
                            }
                        }
                        for (entry in classes) {
                            val contract = entry.name.startsWith("com/radiance/render/contract/")
                            val source = if (contract) outer else game
                            val other = if (contract) game else outer
                            check(other.getEntry(entry.name) == null) {
                                "Duplicate API across class loaders: $entry"
                            }
                            val shipped =
                                checkNotNull(source.getEntry(entry.name)) {
                                    "API missing in runtime: $entry"
                                }
                            check(
                                api.getInputStream(entry)
                                    .readBytes()
                                    .contentEquals(source.getInputStream(shipped).readBytes()),
                            ) {
                                "API differs from runtime: $entry"
                            }
                        }
                    }
                }
                check(outer.getEntry("META-INF/neoforge.mods.toml") == null) {
                    "SERVICE JAR must not declare a GAME mod"
                }
                for (name in
                    listOf(
                        "mcmod.info",
                        "META-INF/radiance/runtime.index",
                        "META-INF/radiance/game.path",
                        "META-INF/radiance/game.sha256",
                    )) check(outer.getEntry(name) != null) { "Missing $name" }
                val scope =
                    outer
                        .getInputStream(
                            outer.getEntry("META-INF/radiance/distribution-scope.properties"),
                        )
                        .bufferedReader()
                        .readText()
                check(
                    scope.contains("scope=local-validation") &&
                        scope.contains("publicBinaryDistributionApproved=false"),
                )
                val path =
                    outer
                        .getInputStream(outer.getEntry("META-INF/radiance/game.path"))
                        .bufferedReader()
                        .readText()
                        .trim()
                val bytes = outer.getInputStream(outer.getEntry(path)).readAllBytes()
                val hash =
                    MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") {
                        "%02x".format(it)
                    }
                check(
                    hash ==
                        outer
                            .getInputStream(outer.getEntry("META-INF/radiance/game.sha256"))
                            .bufferedReader()
                            .readText()
                            .trim(),
                )
            }
        }
    }

tasks.register("verifyPublicDistributionGate") {
    doLast {
        error(
            "Public native-runtime distribution approval remains unresolved. Local validation is allowed.",
        )
    }
}

tasks.register("publicDistributionJar") { dependsOn("verifyPublicDistributionGate") }

val verifyMavenDevelopmentArtifact =
    tasks.register("verifyMavenDevelopmentArtifact") {
        dependsOn(gameJar)
        doLast {
            ZipFile(gameJar.get().archiveFile.get().asFile).use { game ->
                check(game.getEntry("META-INF/neoforge.mods.toml") != null)
                check(
                    game.entries().asSequence().none {
                        it.name.startsWith("com/radiance/bootstrap/") ||
                            it.name == "core.dll" ||
                            it.name.startsWith("dlss/") ||
                            it.name.startsWith("fsr/") ||
                            it.name.startsWith("shaders/")
                    },
                )
            }
        }
    }

tasks.named("check") {
    dependsOn(
        verifyJniHeaders,
        bootstrapTest,
        probeTest,
        verifyDistributedJar,
        verifyMavenDevelopmentArtifact,
    )
}

publishing {
    publications.create<MavenPublication>("renderApi") {
        artifactId = "radiance-api"
        artifact(renderApiJar)
        pom {
            name.set("Radiance render contracts")
            description.set(
                "Compile-only render API. Runtime types are supplied by the Radiance mod.",
            )
        }
    }
    publications.create<MavenPublication>("mavenJava") {
        artifactId = "Radiance-game"
        from(components["java"])
        artifact(renderHostJar)
        pom {
            name.set("Radiance GAME development artifact")
            description.set(
                "Internal GAME-layer artifact for compile-time integration; not an installable mod distribution.",
            )
        }
    }
}

val probeDevelopmentJar =
    tasks.register<Jar>("probeDevelopmentJar") {
        dependsOn(tasks.named(probe.classesTaskName))
        archiveBaseName.set("Radiance-probe")
        destinationDirectory.set(layout.buildDirectory.dir("intermediates/probe"))
        from(probe.output)
    }

val gameAccess = file("src/main/resources/META-INF/accesstransformer.cfg")

publishing.publications.create<MavenPublication>("probeDevelopment") {
    artifactId = "Radiance-probe"
    artifact(probeDevelopmentJar)
    artifact(gameAccess) {
        classifier = "access"
        extension = "cfg"
    }
}

neoForge {
    accessTransformers.from(
        gameAccess,
        file("src/probe/resources/META-INF/accesstransformer.cfg"),
    )
    mods.create("radianceBootstrap") { sourceSet(bootstrap) }
    runs.configureEach {
        if (name !in listOf("packagedClient", "packagedServer", "manualBase", "manualFull"))
            additionalRuntimeClasspathConfiguration.dependencies.add(libs.snakeyaml.get())
    }
    for (name in listOf("packagedClient", "packagedServer", "manualBase", "manualFull")) {
        runs.create(name) {
            if (name == "packagedServer") server() else client()
            if (name != "packagedServer")
                programArguments.addAll(
                    if (name.startsWith("manual")) manualClientProfile.gameArguments()
                    else automaticClientProfile.gameArguments(),
                )
            loadedMods.set(emptyList())
            sourceSet.set(packaged)
        }
    }
}

for (name in listOf("packagedClient", "packagedServer", "manualBase", "manualFull")) {
    val manualRun = name.startsWith("manual")
    val runDirectory = layout.buildDirectory.dir("run/$name")
    val prepare =
        tasks.register<Sync>("prepare${name.replaceFirstChar { it.uppercase() }}") {
            dependsOn(distributedJar)
            from(distributedJar.flatMap { it.archiveFile })
            if (manualRun) manualClientProfile.mods().forEach { from(facts.input(it)) }
            if (name == "manualFull")
                from(
                    listOf(
                        facts.input("create"),
                        facts.input("sable"),
                        facts.input("aeronautics_bundled"),
                    ),
                )
            into(runDirectory.map { it.dir("mods") })
            doLast {
                val directory = runDirectory.get().asFile
                val options = directory.resolve("options.txt")
                val rows =
                    if (options.isFile)
                        options.readLines().filterNot {
                            it.startsWith("soundCategory_master:") ||
                                it.startsWith("soundCategory_music:") ||
                                it.startsWith("overrideWidth:") ||
                                it.startsWith("overrideHeight:") ||
                                it.startsWith("fullscreen:") ||
                                it.startsWith("onboardAccessibility:")
                        }
                    else emptyList()
                val masterVolume = if (manualRun) 0.5 else 0.0
                val mutedMusic = 0.0
                options.writeText(
                    (rows +
                            listOf(
                                "soundCategory_master:$masterVolume",
                                "soundCategory_music:$mutedMusic",
                                "overrideWidth:0",
                                "overrideHeight:0",
                                "fullscreen:false",
                                "onboardAccessibility:false",
                            ))
                        .joinToString("\n", postfix = "\n"),
                )
            }
        }
    tasks.withType<JavaExec>().configureEach {
        if (this.name == "run${name.replaceFirstChar { it.uppercase() }}") {
            dependsOn(prepare, verifyDistributedJar)
            doFirst { environment.remove("MOD_CLASSES") }
        }
    }
}

val cityComparisonLabel = providers.gradleProperty("cityComparisonLabel")
val cityComparisonPlan = providers.gradleProperty("cityComparisonPlan")
val cityComparisonSeconds = providers.gradleProperty("cityComparisonSeconds")
val comparisonAgent =
    rootProject.file(
        "components/render_diagnostics/build/benchmark-support/radiance-benchmark-agent.jar",
    )
val comparisonTarget = projectDir.name

tasks.withType<JavaExec>().configureEach {
    if (name.startsWith("runValidation")) {
        dependsOn(gradle.includedBuild("render_diagnostics").task(":prepareGameValidation"))
        environment("RADIANCE_AUDIT_SMOKE", "1")
        if (name.contains("ConformanceBenchmark")) {
            jvmArgs(
                "-javaagent:${rootProject.file("components/render_diagnostics/build/benchmark-support/radiance-benchmark-agent.jar")}",
            )
        }
        if (
            name == "runValidationPerformanceSceneDiagnosisClient" && cityComparisonLabel.isPresent
        ) {
            environment("RADIANCE_CHUNK_PERF", "1")
            jvmArgs(
                "-javaagent:$comparisonAgent",
                "-Dradiance.audit.benchmark=true",
                "-Dradiance.audit.benchmark.version=$comparisonTarget",
                "-Dradiance.audit.experiments=true",
                "-Dradiance.audit.correctnessOnly=true",
                "-Dradiance.audit.unattended=true",
                "-Dradiance.audit.cityComparison=true",
                "-Dradiance.audit.cityLabel=${cityComparisonLabel.get()}",
            )
            cityComparisonPlan.orNull?.let {
                jvmArgs("-Dradiance.audit.cityProfilePlan=$it")
            }
            cityComparisonSeconds.orNull?.let {
                jvmArgs("-Dradiance.audit.cityProfileSeconds=$it")
            }
        }
    }
}

// Process-local diagnostics start before SERVICE creates Vulkan; never enter the release JAR.
val gpuDiagnostics = providers.gradleProperty("gpuDiagnostics").getOrElse("aftermath")

require(gpuDiagnostics in listOf("off", "light", "aftermath")) {
    "gpuDiagnostics must be off, light or aftermath"
}

tasks.withType<JavaExec>().configureEach {
    if (name.startsWith("run") && !name.contains("Server") && !name.contains("Data")) {
        val localAgent =
            gpuDiagnostics == "aftermath" && System.getProperty("os.name").startsWith("Windows")
        environment("MCVR_DEVICE_LOSS_TRACE", if (gpuDiagnostics == "off") "0" else "1")
        environment("MCVR_LOCAL_AFTERMATH", if (localAgent) "1" else "0")
        if (localAgent) {
            dependsOn(gradle.includedBuild("render_diagnostics").task(":buildAftermathAgent"))
            jvmArgs(
                "-agentpath:${rootProject.file("components/render_diagnostics/build/native/aftermath/RelWithDebInfo/radiance-aftermath-agent.dll")}=gpu-diagnostics",
            )
        }
        doFirst {
            logger.lifecycle(
                "Local GPU diagnostics: mode=$gpuDiagnostics; Aftermath agent=$localAgent; heavy validation is not enabled by this profile",
            )
        }
    }
}

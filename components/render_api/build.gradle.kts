plugins { `java-library` }

tasks.compileJava {
    options.compilerArgs.addAll(listOf("--limit-modules", "java.base"))
    doFirst { check(classpath.isEmpty) { "Render contracts must compile against java.base alone" } }
}

val generatedRenderAbi = layout.buildDirectory.dir("generated/sources/renderAbi/java")
val generateRenderAbi =
    tasks.register<Exec>("generateRenderAbi") {
        val source = file("../native_renderer/src/common/render_abi.def")
        val generator = file("../native_renderer/tools/generate_java_abi.py")
        inputs.files(source, generator)
        outputs.dir(generatedRenderAbi)
        commandLine(
            "python",
            generator,
            source,
            generatedRenderAbi.get().file("com/radiance/render/contract/RenderAbi.java").asFile,
        )
    }

sourceSets.main { java.srcDir(generateRenderAbi) }

package org.lineageos.pcterminal.store

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.Orientation
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyGridScope
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.pager.HorizontalPager
import androidx.compose.foundation.pager.rememberPagerState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowLeft
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material.icons.automirrored.filled.OpenInNew
import androidx.compose.material.icons.filled.Check
import androidx.compose.material.icons.filled.MoreVert
import androidx.compose.material.icons.filled.Update
import androidx.compose.material.icons.filled.Verified
import androidx.compose.material.icons.outlined.Build
import androidx.compose.material.icons.outlined.BusinessCenter
import androidx.compose.material.icons.outlined.Code
import androidx.compose.material.icons.outlined.Description
import androidx.compose.material.icons.outlined.Download
import androidx.compose.material.icons.outlined.Inventory2
import androidx.compose.material.icons.outlined.Language
import androidx.compose.material.icons.outlined.Layers
import androidx.compose.material.icons.outlined.Memory
import androidx.compose.material.icons.outlined.MusicNote
import androidx.compose.material.icons.outlined.Notifications
import androidx.compose.material.icons.outlined.Palette
import androidx.compose.material.icons.outlined.School
import androidx.compose.material.icons.outlined.Science
import androidx.compose.material.icons.outlined.SportsEsports
import androidx.compose.material.icons.outlined.Storage
import androidx.compose.material.icons.outlined.VerifiedUser
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ColorScheme
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.FilledTonalButton
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.produceState
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.draw.rotate
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.lerp
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.platform.LocalUriHandler
import androidx.compose.ui.res.pluralStringResource
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.lineageos.pcterminal.R
import org.lineageos.pcterminal.core.Formats
import org.lineageos.pcterminal.core.flatpak.DistroApp
import org.lineageos.pcterminal.core.flatpak.DistroInfo
import org.lineageos.pcterminal.core.flatpak.Flathub
import org.lineageos.pcterminal.core.flatpak.InstalledApp
import org.lineageos.pcterminal.core.flatpak.InstalledPackage
import org.lineageos.pcterminal.core.flatpak.Installation
import org.lineageos.pcterminal.core.flatpak.StoreApp
import org.lineageos.pcterminal.core.flatpak.StoreList
import org.lineageos.pcui.scroll.desktopScroll

private val PAGE_PADDING = PaddingValues(start = 28.dp, end = 28.dp, top = 6.dp, bottom = 28.dp)
private const val ICON_PIXELS = 128
private const val SCREENSHOT_PIXELS = 1024
private val CARD_MIN_WIDTH = 190.dp
private val GAP = 14.dp
private const val FEATURED_COUNT = 5
private const val FEATURED_TURN_MS = 8_000L
private const val ABOUT_PARAGRAPHS = 3

private val FEATURED = FeedSource.Listed(StoreList.TRENDING)

private val LIST_TITLES: Map<StoreList, Int> = mapOf(
    StoreList.POPULAR to R.string.store_list_popular,
    StoreList.TRENDING to R.string.store_list_trending,
    StoreList.RECENTLY_ADDED to R.string.store_list_new,
    StoreList.RECENTLY_UPDATED to R.string.store_list_new_updated,
)

/** Flathub's categories with the store's titles, icons and the tile's hue. */
private class CategoryStyle(val title: Int, val icon: ImageVector, val hue: Color)

private val CATEGORIES: Map<String, CategoryStyle> = mapOf(
    "audiovideo" to CategoryStyle(R.string.store_category_audiovideo, Icons.Outlined.MusicNote, Color(0xFFE0663A)),
    "development" to CategoryStyle(R.string.store_category_development, Icons.Outlined.Code, Color(0xFF3D7BD9)),
    "education" to CategoryStyle(R.string.store_category_education, Icons.Outlined.School, Color(0xFF2E9E6A)),
    "game" to CategoryStyle(R.string.store_category_game, Icons.Outlined.SportsEsports, Color(0xFF8B5CD6)),
    "graphics" to CategoryStyle(R.string.store_category_graphics, Icons.Outlined.Palette, Color(0xFFD9468A)),
    "network" to CategoryStyle(R.string.store_category_network, Icons.Outlined.Language, Color(0xFF1D9BB0)),
    "office" to CategoryStyle(R.string.store_category_office, Icons.Outlined.BusinessCenter, Color(0xFFC98A12)),
    "science" to CategoryStyle(R.string.store_category_science, Icons.Outlined.Science, Color(0xFF4B9E2F)),
    "system" to CategoryStyle(R.string.store_category_system, Icons.Outlined.Memory, Color(0xFF7A7F8C)),
    "utility" to CategoryStyle(R.string.store_category_utility, Icons.Outlined.Build, Color(0xFFB5652D)),
)

/** The shelves of Explore's home: Popular, New and updated, then one per category. */
private class ShelfSpec(val source: FeedSource, val title: Int)

private val HOME_SHELVES: List<ShelfSpec> = listOf(
    ShelfSpec(FeedSource.Listed(StoreList.POPULAR), R.string.store_list_popular),
    ShelfSpec(FeedSource.Listed(StoreList.RECENTLY_UPDATED), R.string.store_list_new_updated),
) + Flathub.CATEGORIES.map { ShelfSpec(FeedSource.Category(it), CATEGORIES.getValue(it).title) }

/** Source colors: Flathub's blue for each theme, each distro's own; others take the theme's tertiary color. */
private val FLATHUB_COLORS: Map<Boolean, Color> = mapOf(false to Color(0xFF3B78C4), true to Color(0xFF8CB8EF))

private val DISTRO_COLORS: Map<String, Color> = mapOf(
    "ubuntu" to Color(0xFFE2622F),
    "debian" to Color(0xFFD70A53),
    "fedora" to Color(0xFF3F73C7),
    "arch" to Color(0xFF1A96CF),
    "archlinux" to Color(0xFF1A96CF),
    "cachyos" to Color(0xFF00AA89),
    "mint" to Color(0xFF86BE43),
    "kali" to Color(0xFF367BF0),
)

/** Featured backgrounds for icons without a clear color. */
private val FEATURED_COLORS = listOf(Color(0xFF235FAE), Color(0xFF7B3FB0), Color(0xFF1F7A5C), Color(0xFFB0452F), Color(0xFF2F6F8F))

@Composable
private fun isDarkTheme(): Boolean = MaterialTheme.colorScheme.surface.luminance() < 0.5f

@Composable
private fun flathubColor(): Color = FLATHUB_COLORS.getValue(isDarkTheme())

@Composable
fun distroColor(distro: String): Color = DISTRO_COLORS[distro] ?: MaterialTheme.colorScheme.tertiary

// ---- the apps as cards and rows know them -------------------------------------------------------------

private fun refOf(app: StoreApp, ui: StoreUi) = AppRef(app.appId, ui.distroIds[app.appId], app.name, app.summary, app.iconUrl, app.isVerified)

private fun refOf(app: DistroApp) = AppRef(app.flathubId, app.packageName, app.name, app.summary, app.flathubId?.let(Flathub::buildIconUrl))

private fun refOf(app: InstalledApp, ui: StoreUi) = AppRef(app.appId, ui.distroIds[app.appId], app.name, iconUrl = Flathub.buildIconUrl(app.appId))

private fun refOf(app: InstalledPackage, ui: StoreUi) = AppRef(
    app.flathubId,
    app.packageName,
    app.name,
    iconUrl = app.iconPath?.let { path -> ui.container?.let { RemoteImages.containerKey(it, path) } } ?: app.flathubId?.let(Flathub::buildIconUrl),
)

/** The small label on a card: an update waiting, installed (from either source), or nothing. */
private enum class AppState { UPDATE, INSTALLED }

private fun stateOf(ref: AppRef, ui: StoreUi): AppState? {
    val hasUpdate = ref.flathubId?.let { it in ui.updateIds } == true
    val isInstalled = ref.flathubId?.let { it in ui.installedIds } == true || ref.packageName?.let { it in ui.distroPackages } == true
    return AppState.UPDATE.takeIf { hasUpdate } ?: AppState.INSTALLED.takeIf { isInstalled }
}

// ---- Explore ----------------------------------------------------------------------------------------------

@Composable
fun DiscoverPage(ui: StoreUi, viewModel: StoreViewModel) {
    ui.browse?.let { return BrowsePage(it, ui, viewModel) }
    val listState = rememberLazyListState()
    val isDistroOnly = ui.filter == SourceFilter.DISTRO
    LazyColumn(Modifier.fillMaxSize().desktopScroll(listState), state = listState, contentPadding = PAGE_PADDING) {
        if (!isDistroOnly) item(key = "featured") { Featured(ui, viewModel) }
        ui.distroInfo?.takeIf { isDistroOnly }?.let { info -> item(key = "distro") { DistroHint(info) } }
        if (!isDistroOnly) {
            item(key = "categories") {
                Column {
                    SectionTitle(stringResource(R.string.store_categories))
                    CategoryTiles(viewModel)
                }
            }
        }
        HOME_SHELVES.forEach { shelf -> item(key = shelf.title) { Column { ShelfSection(shelf, ui, viewModel) } } }
    }
}

@Composable
private fun SectionTitle(text: String, action: (@Composable () -> Unit)? = null) {
    Row(Modifier.fillMaxWidth().padding(top = 26.dp, bottom = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(text, Modifier.weight(1f), style = MaterialTheme.typography.titleLarge.copy(fontSize = 18.sp), fontWeight = FontWeight.SemiBold)
        action?.invoke()
    }
}

/** Search finds the distro's apps; the shelves show Flathub's apps it has too (when AppStream knows them). */
@Composable
private fun DistroHint(info: DistroInfo) {
    Row(
        Modifier.fillMaxWidth().padding(top = 8.dp).clip(RoundedCornerShape(20.dp)).background(MaterialTheme.colorScheme.surfaceContainerLow).padding(18.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        PackageIcon(info.id, 40.dp)
        Text(stringResource(R.string.store_distro_hint, info.label), style = MaterialTheme.typography.bodyLarge)
    }
}

/** Trending apps, one at a time with arrows and dots, turning every few seconds. */
@Composable
private fun Featured(ui: StoreUi, viewModel: StoreViewModel) {
    LaunchedEffect(Unit) { viewModel.loadShelf(FEATURED) }
    val apps = (ui.shelves[FEATURED] as? Shelf.Loaded)?.apps?.take(FEATURED_COUNT).orEmpty()
    val shape = RoundedCornerShape(28.dp)
    if (apps.isEmpty()) return Box(Modifier.fillMaxWidth().height(262.dp).clip(shape).background(MaterialTheme.colorScheme.surfaceContainerLow))
    val pager = rememberPagerState { apps.size }
    val scope = rememberCoroutineScope()
    LaunchedEffect(pager, apps.size) {
        while (true) {
            delay(FEATURED_TURN_MS)
            pager.animateScrollToPage((pager.currentPage + 1) % apps.size)
        }
    }
    Box(Modifier.fillMaxWidth().height(262.dp).clip(shape)) {
        HorizontalPager(state = pager, modifier = Modifier.fillMaxSize()) { page -> FeaturedSlide(apps[page], ui, viewModel) }
        CarouselArrow(Icons.AutoMirrored.Filled.KeyboardArrowLeft, Modifier.align(Alignment.CenterStart).padding(start = 12.dp)) {
            scope.launch { pager.animateScrollToPage((pager.currentPage - 1 + apps.size) % apps.size) }
        }
        CarouselArrow(Icons.AutoMirrored.Filled.KeyboardArrowRight, Modifier.align(Alignment.CenterEnd).padding(end = 12.dp)) {
            scope.launch { pager.animateScrollToPage((pager.currentPage + 1) % apps.size) }
        }
        Row(Modifier.align(Alignment.BottomStart).padding(start = 40.dp, bottom = 20.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            apps.indices.forEach { index ->
                val isCurrent = index == pager.currentPage
                Box(Modifier.height(8.dp).width(DOT_WIDTHS.getValue(isCurrent)).clip(CircleShape).background(Color.White.copy(alpha = DOT_ALPHAS.getValue(isCurrent))))
            }
        }
    }
}

/** The carousel's dots: the current one long and opaque. */
private val DOT_WIDTHS: Map<Boolean, Dp> = mapOf(true to 22.dp, false to 8.dp)
private val DOT_ALPHAS: Map<Boolean, Float> = mapOf(true to 1f, false to 0.45f)

@Composable
private fun CarouselArrow(icon: ImageVector, modifier: Modifier, onClick: () -> Unit) {
    IconButton(onClick = onClick, modifier = modifier.size(36.dp).clip(CircleShape).background(Color.White.copy(alpha = 0.18f))) {
        Icon(icon, null, tint = Color.White)
    }
}

@Composable
private fun FeaturedSlide(app: StoreApp, ui: StoreUi, viewModel: StoreViewModel) {
    val ref = refOf(app, ui)
    val icon by rememberRemoteImage(app.iconUrl, ICON_PIXELS)
    val accent = remember(icon) { icon?.let(RemoteImages::findAccent) } ?: FEATURED_COLORS[Math.floorMod(app.appId.hashCode(), FEATURED_COLORS.size)]
    val shot by produceState<String?>(null, app.appId) { value = withContext(Dispatchers.IO) { FlathubClient.fetchFirstScreenshot(app.appId) } }
    val isInstalled = app.appId in ui.installedIds
    val isIdle = ui.task == null && ui.setup == Setup.Ready
    BoxWithConstraints(
        Modifier.fillMaxSize().drawBehind {
            drawRect(Brush.linearGradient(listOf(lerp(accent, Color.Black, 0.65f), lerp(accent, Color.Black, 0.25f))))
            drawRect(Brush.radialGradient(listOf(accent.copy(alpha = 0.55f), Color.Transparent), Offset(size.width * 0.85f, size.height * 0.3f), size.width * 0.5f))
        },
    ) {
        val hasShot = maxWidth > 860.dp
        if (hasShot) shot?.let { FeaturedShot(it, Modifier.align(Alignment.TopEnd).padding(top = 34.dp, end = 76.dp)) }
        Column(Modifier.padding(start = 40.dp, top = 30.dp, end = 40.dp).width(470.dp)) {
            Text(stringResource(R.string.store_featured).uppercase(), color = Color.White.copy(alpha = 0.85f), style = MaterialTheme.typography.labelMedium, letterSpacing = 0.8.sp)
            Row(Modifier.padding(top = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
                AppIcon(app.iconUrl, 56.dp)
                Text(app.name, color = Color.White, fontSize = 34.sp, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis)
            }
            Text(app.summary, Modifier.padding(top = 6.dp, bottom = 20.dp), color = Color.White.copy(alpha = 0.9f), fontSize = 15.sp, maxLines = 2, overflow = TextOverflow.Ellipsis)
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                val colors = ButtonDefaults.buttonColors(containerColor = Color.White, contentColor = Color(0xFF1D2433))
                if (isInstalled) Button(onClick = { viewModel.open(ref, AppSource.FLATHUB) }, enabled = isIdle, colors = colors) { Text(stringResource(R.string.store_action_open)) }
                if (!isInstalled) {
                    Button(onClick = { viewModel.install(ref, AppSource.FLATHUB) }, enabled = isIdle, colors = colors) {
                        Icon(Icons.Outlined.Download, null, Modifier.size(18.dp))
                        Text(stringResource(R.string.store_action_install), Modifier.padding(start = 8.dp))
                    }
                }
                OutlinedButton(
                    onClick = { viewModel.openDetails(ref) },
                    colors = ButtonDefaults.outlinedButtonColors(containerColor = Color.White.copy(alpha = 0.14f), contentColor = Color.White),
                    border = androidx.compose.foundation.BorderStroke(1.dp, Color.White.copy(alpha = 0.35f)),
                ) { Text(stringResource(R.string.store_see_details)) }
            }
        }
    }
}

@Composable
private fun FeaturedShot(url: String, modifier: Modifier) {
    val image by rememberRemoteImage(url, SCREENSHOT_PIXELS)
    val current = image ?: return
    val shape = RoundedCornerShape(14.dp)
    Image(
        current,
        contentDescription = null,
        modifier = modifier.size(width = 420.dp, height = 262.dp).rotate(-3f).shadow(18.dp, shape).clip(shape),
        contentScale = ContentScale.Crop,
    )
}

@Composable
private fun CategoryTiles(viewModel: StoreViewModel) {
    GridRows(Flathub.CATEGORIES, minCell = 170.dp, spacing = 12.dp) { category ->
        val style = CATEGORIES.getValue(category)
        val colors = MaterialTheme.colorScheme
        Row(
            Modifier.fillMaxWidth().height(60.dp).clip(RoundedCornerShape(16.dp)).background(lerp(colors.surfaceContainerLow, style.hue, 0.14f))
                .clickable { viewModel.browse(FeedSource.Category(category)) }.padding(horizontal = 16.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Box(Modifier.size(34.dp).clip(RoundedCornerShape(11.dp)).background(style.hue.copy(alpha = 0.26f)), contentAlignment = Alignment.Center) {
                Icon(style.icon, null, Modifier.size(20.dp), tint = lerp(style.hue, colors.onSurface, 0.25f))
            }
            Text(stringResource(style.title), fontWeight = FontWeight.Medium, maxLines = 1, overflow = TextOverflow.Ellipsis)
        }
    }
}

/**
 * One row of large cards, as many as fit, and See all. With the distro filter, only the apps the distro has too, and
 * nothing when it has none of them.
 */
@Composable
private fun ShelfSection(spec: ShelfSpec, ui: StoreUi, viewModel: StoreViewModel) {
    LaunchedEffect(spec.source) { viewModel.loadShelf(spec.source) }
    val isDistroOnly = ui.filter == SourceFilter.DISTRO
    val shelf = ui.shelves[spec.source] ?: Shelf.Loading
    if (isDistroOnly && shelf !is Shelf.Loaded) return
    val apps = (shelf as? Shelf.Loaded)?.apps.orEmpty().filter { !isDistroOnly || it.appId in ui.distroIds }
    if (shelf is Shelf.Loaded && apps.isEmpty()) return
    SectionTitle(stringResource(spec.title)) {
        if (!isDistroOnly) {
            TextButton(onClick = { viewModel.browse(spec.source) }) {
                Text(stringResource(R.string.store_see_all))
                Icon(Icons.AutoMirrored.Filled.KeyboardArrowRight, null, Modifier.size(16.dp))
            }
        }
    }
    if (shelf == Shelf.Failed) return Problem(R.string.store_offline, R.string.store_retry) { viewModel.loadShelf(spec.source) }
    if (shelf == Shelf.Loading) return Box(Modifier.fillMaxWidth().height(176.dp).clip(RoundedCornerShape(20.dp)).background(MaterialTheme.colorScheme.surfaceContainerLow))
    GridRows(apps, minCell = CARD_MIN_WIDTH, spacing = GAP, maxRows = 1) { app ->
        val ref = refOf(app, ui)
        AppCard(ref, ui) { viewModel.openDetails(ref) }
    }
}

/** [items] in rows of as many cells of at least [minCell] as fit, each row filling the width. */
@Composable
private fun <T> GridRows(items: List<T>, minCell: Dp, spacing: Dp, maxRows: Int = Int.MAX_VALUE, content: @Composable (T) -> Unit) {
    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val columns = maxOf(1, ((maxWidth + spacing) / (minCell + spacing)).toInt())
        Column(verticalArrangement = Arrangement.spacedBy(spacing)) {
            items.chunked(columns).take(maxRows).forEach { row ->
                Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(spacing)) {
                    row.forEach { item -> Box(Modifier.weight(1f)) { content(item) } }
                    repeat(columns - row.size) { Spacer(Modifier.weight(1f)) }
                }
            }
        }
    }
}

/** A large card: icon, name, two lines of summary, the source badges and the app's state. */
@Composable
private fun AppCard(ref: AppRef, ui: StoreUi, onClick: () -> Unit) {
    val colors = MaterialTheme.colorScheme
    Column(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(colors.surfaceContainerLow).clickable(onClick = onClick).padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        AppIcon(ref.iconUrl, 56.dp, packageOf(ref, ui))
        NameLine(ref.name, ref.isVerified, MaterialTheme.typography.titleMedium.copy(fontSize = 15.sp), Modifier.padding(top = 8.dp))
        Text(ref.summary, style = MaterialTheme.typography.bodyMedium.copy(fontSize = 13.sp), color = colors.onSurfaceVariant, minLines = 2, maxLines = 2, overflow = TextOverflow.Ellipsis)
        Row(Modifier.padding(top = 4.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(4.dp)) {
            SourceBadges(ref, ui, isLong = false)
            Spacer(Modifier.weight(1f))
            stateOf(ref, ui)?.let { StateLabel(it) }
        }
    }
}

/** The distro a card's placeholder icon takes its color from, for apps only the distro has. */
private fun packageOf(ref: AppRef, ui: StoreUi): String? = ui.distroInfo?.id?.takeIf { ref.flathubId == null }

@Composable
private fun StateLabel(state: AppState) {
    val colors = MaterialTheme.colorScheme
    val (icon, text, color) = STATE_LOOKS.getValue(state)
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(3.dp)) {
        Icon(icon, null, Modifier.size(13.dp), tint = color(colors))
        Text(stringResource(text), style = MaterialTheme.typography.labelMedium, fontWeight = FontWeight.SemiBold, color = color(colors))
    }
}

private val STATE_LOOKS: Map<AppState, Triple<ImageVector, Int, (ColorScheme) -> Color>> = mapOf(
    AppState.UPDATE to Triple(Icons.Filled.Update, R.string.store_badge_update, { scheme: ColorScheme -> scheme.primary }),
    AppState.INSTALLED to Triple(Icons.Filled.Check, R.string.store_badge_installed, { scheme: ColorScheme -> scheme.tertiary }),
)

@Composable
private fun NameLine(name: String, isVerified: Boolean, style: TextStyle, modifier: Modifier = Modifier) {
    Row(modifier, verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(5.dp)) {
        Text(name, style = style, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false))
        if (isVerified) Icon(Icons.Filled.Verified, stringResource(R.string.store_verified), Modifier.size(16.dp), tint = MaterialTheme.colorScheme.primary)
    }
}

// ---- sources ----------------------------------------------------------------------------------------------

/** Flathub's badge when the app is there, the distro's when its repositories have it. */
@Composable
private fun SourceBadges(ref: AppRef, ui: StoreUi, isLong: Boolean) {
    if (ref.flathubId != null) FlathubBadge()
    val info = ui.distroInfo ?: return
    if (ref.packageName != null || ref.flathubId?.let { it in ui.distroIds } == true) DistroBadge(info, isLong)
}

@Composable
private fun FlathubBadge() {
    val color = flathubColor()
    SourceTag(stringResource(R.string.store_source_flathub), color) {
        Icon(Icons.Outlined.Layers, null, Modifier.size(12.dp), tint = lerp(color, MaterialTheme.colorScheme.onSurface, 0.22f))
    }
}

@Composable
private fun DistroBadge(info: DistroInfo, isLong: Boolean) {
    val color = distroColor(info.id)
    SourceTag(info.label.takeIf { isLong } ?: info.manager.code, color) { Box(Modifier.size(7.dp).clip(CircleShape).background(color)) }
}

@Composable
private fun SourceTag(text: String, color: Color, leading: @Composable () -> Unit) {
    Row(
        Modifier.height(20.dp).clip(RoundedCornerShape(6.dp)).background(color.copy(alpha = 0.15f)).padding(horizontal = 7.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        leading()
        Text(text, style = MaterialTheme.typography.labelSmall, fontWeight = FontWeight.SemiBold, color = lerp(color, MaterialTheme.colorScheme.onSurface, 0.3f), maxLines = 1)
    }
}

/** A distro's round mark, in its color. */
@Composable
fun DistroMark(distro: String, size: Dp) {
    val color = distroColor(distro)
    Canvas(Modifier.size(size)) {
        val radius = this.size.minDimension / 2
        drawCircle(color, radius)
        drawCircle(Color.White, radius * 0.6f)
        drawCircle(color, radius * 0.5f)
        drawCircle(Color.White, radius * 0.2f)
    }
}

@Composable
private fun PackageIcon(distro: String?, size: Dp) {
    val color = distro?.let { distroColor(it) } ?: MaterialTheme.colorScheme.secondary
    Box(
        Modifier.size(size).clip(RoundedCornerShape(size * 0.3f)).background(lerp(MaterialTheme.colorScheme.surfaceContainerHigh, color, 0.18f)),
        contentAlignment = Alignment.Center,
    ) {
        Icon(Icons.Outlined.Inventory2, null, Modifier.size(size * 0.55f), tint = lerp(color, MaterialTheme.colorScheme.onSurface, 0.25f))
    }
}

/** The app's icon; while it loads or when there is none, a package placeholder in the source's color. */
@Composable
private fun AppIcon(url: String?, size: Dp, distro: String? = null) {
    val image by rememberRemoteImage(url, ICON_PIXELS)
    val current = image ?: return PackageIcon(distro, size)
    Image(current, contentDescription = null, modifier = Modifier.size(size).clip(RoundedCornerShape(size * 0.22f)))
}

// ---- a whole list: See all, a category, a search ------------------------------------------------------------

private val BROWSE_TITLES: Map<Class<out FeedSource>, @Composable (FeedSource) -> String> = mapOf(
    FeedSource.Listed::class.java to { source -> stringResource(LIST_TITLES.getValue((source as FeedSource.Listed).list)) },
    FeedSource.Category::class.java to { source -> stringResource(CATEGORIES.getValue((source as FeedSource.Category).category).title) },
    FeedSource.Search::class.java to { source -> stringResource(R.string.store_results_for, (source as FeedSource.Search).query) },
)

/**
 * Flathub's part (the whole list, more as it scrolls) and, for a search, the distro's apps Flathub did not list. With
 * both, Flathub's part grows with Show more instead, so the distro's part stays reachable.
 */
@Composable
private fun BrowsePage(source: FeedSource, ui: StoreUi, viewModel: StoreViewModel) {
    val gridState = rememberLazyGridState()
    val info = ui.distroInfo
    val distroSearch = ui.distroSearch?.takeIf { source is FeedSource.Search && ui.shows(AppSource.DISTRO) }
    val isFlathubShown = ui.shows(AppSource.FLATHUB)
    val flathubApps = (ui.feed as? Feed.Loaded)?.apps.orEmpty().takeIf { isFlathubShown }.orEmpty()
    val shownIds = flathubApps.map { it.appId }.toSet()
    val distroApps = (distroSearch as? DistroSearch.Loaded)?.apps.orEmpty().filter { app -> app.flathubId?.let { it in shownIds } != true }
    val isEmpty = (ui.feed is Feed.Loaded || !isFlathubShown) && flathubApps.isEmpty() && distroSearch !is DistroSearch.Loading && distroApps.isEmpty()
    LazyVerticalGrid(
        columns = GridCells.Adaptive(CARD_MIN_WIDTH),
        modifier = Modifier.fillMaxSize().desktopScroll(gridState),
        state = gridState,
        contentPadding = PAGE_PADDING,
        horizontalArrangement = Arrangement.spacedBy(GAP),
        verticalArrangement = Arrangement.spacedBy(GAP),
    ) {
        fullWidth { SectionTitle(BROWSE_TITLES.getValue(source.javaClass)(source)) }
        if (isFlathubShown) flathubPart(ui, viewModel, flathubApps, hasMoreBelow = distroSearch != null)
        if (distroSearch != null && info != null) distroPart(info, distroSearch, distroApps, ui, viewModel)
        if (isEmpty) fullWidth { Problem(R.string.store_nothing_found) }
    }
}

private fun LazyGridScope.fullWidth(content: @Composable () -> Unit) = item(span = { GridItemSpan(maxLineSpan) }) { content() }

private fun LazyGridScope.flathubPart(ui: StoreUi, viewModel: StoreViewModel, apps: List<StoreApp>, hasMoreBelow: Boolean) {
    val feed = ui.feed
    if (feed == Feed.Loading) fullWidth { Centered { CircularProgressIndicator() } }
    if (feed == Feed.Failed) fullWidth { Problem(R.string.store_offline, R.string.store_retry, viewModel::retryFeed) }
    items(apps, key = { "fh:${it.appId}" }) { app ->
        val ref = refOf(app, ui)
        AppCard(ref, ui) { viewModel.openDetails(ref) }
    }
    val loaded = feed as? Feed.Loaded ?: return
    if (!loaded.hasMore) return
    if (hasMoreBelow) fullWidth { Centered { OutlinedButton(onClick = viewModel::loadMore, enabled = !loaded.isLoadingMore) { Text(stringResource(R.string.store_show_more)) } } }
    if (!hasMoreBelow) {
        fullWidth {
            LaunchedEffect(loaded.page) { viewModel.loadMore() }
            Centered { CircularProgressIndicator(Modifier.size(24.dp)) }
        }
    }
}

private fun LazyGridScope.distroPart(info: DistroInfo, search: DistroSearch, apps: List<DistroApp>, ui: StoreUi, viewModel: StoreViewModel) {
    fullWidth {
        Row(Modifier.padding(top = 18.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Box(Modifier.size(8.dp).clip(CircleShape).background(distroColor(info.id)))
            Text(stringResource(R.string.store_from_source, info.label), style = MaterialTheme.typography.titleMedium, fontWeight = FontWeight.SemiBold)
        }
    }
    if (search == DistroSearch.Loading) fullWidth { Centered { CircularProgressIndicator(Modifier.size(24.dp)) } }
    if (search == DistroSearch.Failed) fullWidth { Problem(R.string.store_distro_search_failed) }
    items(apps, key = { "pkg:${it.packageName}" }) { app ->
        val ref = refOf(app)
        AppCard(ref, ui) { viewModel.openDetails(ref) }
    }
}

// ---- Installed and updates ----------------------------------------------------------------------------------

/** The updates on top (Flathub's apps, the distro's packages as one row), then the installed apps of each source. */
@Composable
fun InstalledPage(ui: StoreUi, viewModel: StoreViewModel) {
    val listState = rememberLazyListState()
    var removing by remember { mutableStateOf<Removal?>(null) }
    val query = ui.query.lowercase()
    val flathub = ui.installed.takeIf { ui.shows(AppSource.FLATHUB) && ui.setup == Setup.Ready }?.filter { query in it.name.lowercase() }
    val distro = ui.distroInstalled.takeIf { ui.shows(AppSource.DISTRO) }?.filter { query in it.name.lowercase() }?.sortedBy { it.name.lowercase() }
    val isEmpty = flathub.orEmpty().isEmpty() && distro.orEmpty().isEmpty() && (flathub != null || distro != null)
    LazyColumn(Modifier.fillMaxSize().desktopScroll(listState), state = listState, contentPadding = PAGE_PADDING, verticalArrangement = Arrangement.spacedBy(0.dp)) {
        item(key = "updates") { UpdatesCard(ui, viewModel) }
        flathub?.let { apps ->
            item(key = "flathub-title") { GroupTitle(Icons.Outlined.Layers, stringResource(R.string.store_from_source_count, stringResource(R.string.store_source_flathub), apps.size), ui.container) }
            item(key = "flathub-list") {
                ListCard {
                    apps.forEach { app ->
                        val ref = refOf(app, ui)
                        InstalledRow(ref, ui, describeFlathub(app), hasUpdate = app.appId in ui.updateIds, canOpen = true, source = AppSource.FLATHUB, viewModel = viewModel) {
                            removing = Removal(ref, AppSource.FLATHUB)
                        }
                    }
                }
            }
        }
        ui.distroInfo?.let { info ->
            distro?.let { apps ->
                item(key = "distro-title") { GroupTitle(null, stringResource(R.string.store_from_source_count, info.label, apps.size), null, distroColor(info.id)) }
                item(key = "distro-list") {
                    ListCard {
                        apps.forEach { app ->
                            val ref = refOf(app, ui)
                            val detail = listOf(app.version, stringResource(R.string.store_installation_system)).filter { it.isNotBlank() }.joinToString("  ·  ")
                            InstalledRow(ref, ui, detail, hasUpdate = false, canOpen = !app.isTerminal, source = AppSource.DISTRO, viewModel = viewModel) {
                                removing = Removal(ref, AppSource.DISTRO)
                            }
                        }
                    }
                }
            }
        }
        if (ui.installed == null && ui.setup == Setup.Ready || ui.distroInstalled == null && ui.distro is DistroState.Ready) item { Centered { CircularProgressIndicator() } }
        if (isEmpty) item { Problem(R.string.store_installed_empty) }
    }
    removing?.let { removal ->
        RemoveDialog(removal.ref.name, onDismiss = { removing = null }) {
            removing = null
            viewModel.remove(removal.ref, removal.source)
        }
    }
}

/** The app the person asked to remove, until they confirm. */
private data class Removal(val ref: AppRef, val source: AppSource)

private val INSTALLATION_TITLES: Map<Installation, Int> = mapOf(
    Installation.USER to R.string.store_installation_user,
    Installation.SYSTEM to R.string.store_installation_system,
)

@Composable
private fun describeFlathub(app: InstalledApp): String =
    listOf(app.version, stringResource(INSTALLATION_TITLES.getValue(app.installation))).filter { it.isNotBlank() }.joinToString("  ·  ")

@Composable
private fun GroupTitle(icon: ImageVector?, text: String, container: String?, dot: Color? = null) {
    val color = MaterialTheme.colorScheme.onSurfaceVariant
    Row(Modifier.fillMaxWidth().padding(start = 4.dp, end = 4.dp, top = 22.dp, bottom = 8.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
        icon?.let { Icon(it, null, Modifier.size(16.dp), tint = color) }
        dot?.let { Box(Modifier.size(8.dp).clip(CircleShape).background(it)) }
        Text(text, Modifier.weight(1f), style = MaterialTheme.typography.labelLarge, fontWeight = FontWeight.SemiBold, color = color)
        container?.let { Text(stringResource(R.string.store_container_named, it), style = MaterialTheme.typography.labelLarge, color = color) }
    }
}

@Composable
private fun ListCard(content: @Composable () -> Unit) {
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(24.dp)).background(MaterialTheme.colorScheme.surfaceContainerLow).padding(horizontal = 8.dp, vertical = 6.dp)) {
        content()
    }
}

/** A row of a list card: icon, name, the source badge and details, then what can be done. */
@Composable
private fun ListRow(icon: @Composable () -> Unit, name: String, meta: @Composable () -> Unit, onClick: (() -> Unit)?, actions: @Composable () -> Unit) {
    Row(
        Modifier.fillMaxWidth().heightIn(min = 60.dp).clip(RoundedCornerShape(14.dp)).clickable(enabled = onClick != null) { onClick?.invoke() }
            .padding(horizontal = 14.dp, vertical = 10.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(14.dp),
    ) {
        icon()
        Column(Modifier.weight(1f)) {
            Text(name, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis)
            Row(Modifier.padding(top = 2.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) { meta() }
        }
        actions()
    }
}

@Composable
private fun MetaText(text: String) {
    Text(text, style = MaterialTheme.typography.bodySmall.copy(fontSize = 13.sp), color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis)
}

@Composable
private fun InstalledRow(
    ref: AppRef,
    ui: StoreUi,
    detail: String,
    hasUpdate: Boolean,
    canOpen: Boolean,
    source: AppSource,
    viewModel: StoreViewModel,
    onRemove: () -> Unit,
) {
    val isIdle = ui.task == null
    var isMenuOpen by remember { mutableStateOf(false) }
    ListRow(
        icon = { AppIcon(ref.iconUrl, 40.dp, ui.distroInfo?.id.takeIf { source == AppSource.DISTRO }) },
        name = ref.name,
        meta = {
            SOURCE_BADGES.getValue(source)(ui)
            MetaText(detail)
        },
        onClick = { viewModel.openDetails(ref) },
    ) {
        if (hasUpdate) StateLabel(AppState.UPDATE)
        if (canOpen) OutlinedButton(onClick = { viewModel.open(ref, source) }, enabled = isIdle, contentPadding = SMALL_BUTTON) { Text(stringResource(R.string.store_action_open)) }
        Box {
            IconButton(onClick = { isMenuOpen = true }) { Icon(Icons.Filled.MoreVert, stringResource(R.string.store_more)) }
            DropdownMenu(expanded = isMenuOpen, onDismissRequest = { isMenuOpen = false }) {
                DropdownMenuItem(
                    text = { Text(stringResource(R.string.store_action_remove), color = MaterialTheme.colorScheme.error) },
                    enabled = isIdle,
                    onClick = {
                        isMenuOpen = false
                        onRemove()
                    },
                )
            }
        }
    }
}

private val SMALL_BUTTON = PaddingValues(horizontal = 14.dp, vertical = 4.dp)

private val SOURCE_BADGES: Map<AppSource, @Composable (StoreUi) -> Unit> = mapOf(
    AppSource.FLATHUB to { _ -> FlathubBadge() },
    AppSource.DISTRO to { ui -> ui.distroInfo?.let { DistroBadge(it, isLong = true) } },
)

/** The updates: how many and from where, Check again and Update all, each app, the distro's packages, notifications. */
@Composable
private fun UpdatesCard(ui: StoreUi, viewModel: StoreViewModel) {
    val colors = MaterialTheme.colorScheme
    val updates = ui.updates.orEmpty().takeIf { ui.shows(AppSource.FLATHUB) }.orEmpty()
    val info = ui.distroInfo?.takeIf { ui.shows(AppSource.DISTRO) }
    val packages = ui.systemPackageCount.takeIf { info != null } ?: 0
    val isIdle = ui.task == null
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(24.dp)).background(colors.surfaceContainerLow).padding(start = 8.dp, end = 8.dp, top = 8.dp, bottom = 6.dp)) {
        Row(Modifier.fillMaxWidth().padding(14.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(12.dp)) {
            Box(Modifier.size(40.dp).clip(RoundedCornerShape(13.dp)).background(colors.primaryContainer), contentAlignment = Alignment.Center) {
                Icon(Icons.Filled.Update, null, tint = colors.onPrimaryContainer)
            }
            Column(Modifier.weight(1f)) {
                Text(summarizeUpdates(ui, updates.size, packages), style = MaterialTheme.typography.titleMedium.copy(fontSize = 18.sp), fontWeight = FontWeight.SemiBold)
                describeUpdates(updates.size, packages, info).takeIf { it.isNotEmpty() }?.let {
                    Text(it, style = MaterialTheme.typography.bodySmall, color = colors.onSurfaceVariant)
                }
            }
            OutlinedButton(onClick = viewModel::checkUpdates, enabled = !ui.isCheckingUpdates && isIdle) {
                Icon(Icons.Filled.Update, null, Modifier.size(18.dp))
                Text(stringResource(R.string.store_check_again), Modifier.padding(start = 8.dp))
            }
            Button(onClick = viewModel::updateAll, enabled = (updates.isNotEmpty() || packages > 0) && isIdle) { Text(stringResource(R.string.store_update_all)) }
        }
        val names = ui.installed.orEmpty().associateBy { it.appId }
        updates.forEach { update ->
            val installed = names[update.appId]
            val ref = AppRef(update.appId, null, installed?.name ?: update.appId, iconUrl = Flathub.buildIconUrl(update.appId))
            HorizontalDivider(color = colors.outlineVariant.copy(alpha = 0.6f))
            ListRow(
                icon = { AppIcon(ref.iconUrl, 40.dp) },
                name = ref.name,
                meta = {
                    FlathubBadge()
                    MetaText(listOfNotNull(installed?.version?.takeIf { it.isNotBlank() }, update.version.takeIf { it.isNotBlank() }).joinToString(" → "))
                },
                onClick = { viewModel.openDetails(ref) },
            ) {
                ui.task?.takeIf { it.key == ref.key }?.let { InlineProgress(it) }
                    ?: FilledTonalButton(onClick = { viewModel.update(ref, update.installation) }, enabled = isIdle, contentPadding = SMALL_BUTTON) {
                        Text(stringResource(R.string.store_action_update))
                    }
            }
        }
        info?.takeIf { packages > 0 }?.let { distro ->
            HorizontalDivider(color = colors.outlineVariant.copy(alpha = 0.6f))
            ListRow(
                icon = { PackageIcon(distro.id, 40.dp) },
                name = stringResource(R.string.store_system_packages, distro.name),
                meta = {
                    DistroBadge(distro, isLong = true)
                    MetaText(pluralStringResource(R.plurals.store_packages, packages.toInt(), packages.toInt()))
                },
                onClick = null,
            ) {
                ui.task?.takeIf { it.kind == TaskKind.SYSTEM_UPDATE }?.let { InlineProgress(it) }
                    ?: FilledTonalButton(onClick = viewModel::updateSystem, enabled = isIdle, contentPadding = SMALL_BUTTON) { Text(stringResource(R.string.store_action_update)) }
            }
        }
        HorizontalDivider(Modifier.padding(top = 4.dp), color = colors.outlineVariant)
        Row(Modifier.fillMaxWidth().padding(horizontal = 14.dp, vertical = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
            Icon(Icons.Outlined.Notifications, null, Modifier.padding(horizontal = 9.dp), tint = colors.onSurfaceVariant)
            Text(stringResource(R.string.store_notify_updates), Modifier.weight(1f))
            Switch(checked = ui.isNotifyingUpdates, onCheckedChange = viewModel::setNotifyingUpdates)
        }
    }
}

@Composable
private fun summarizeUpdates(ui: StoreUi, apps: Int, packages: Long): String {
    val count = apps + (1.takeIf { packages > 0 } ?: 0)
    if (ui.isCheckingUpdates) return stringResource(R.string.store_updates_checking)
    if (count == 0) return stringResource(R.string.store_updates_none)
    return pluralStringResource(R.plurals.store_updates_count, count, count)
}

@Composable
private fun describeUpdates(apps: Int, packages: Long, info: DistroInfo?): String = listOfNotNull(
    pluralStringResource(R.plurals.store_updates_from_flathub, apps, apps).takeIf { apps > 0 },
    info?.takeIf { packages > 0 }?.let { pluralStringResource(R.plurals.store_packages_from, packages.toInt(), packages.toInt(), it.label) },
).joinToString(", ")

/** The running task in place of a row's button: its bar and percent. */
@Composable
private fun InlineProgress(task: StoreTask) {
    Row(Modifier.width(220.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        task.progress?.let { progress ->
            LinearProgressIndicator(progress = { progress }, modifier = Modifier.weight(1f))
            Text(stringResource(R.string.store_percent, (progress * 100).toInt()), style = MaterialTheme.typography.bodySmall)
        } ?: LinearProgressIndicator(Modifier.weight(1f))
    }
}

// ---- an app's page ------------------------------------------------------------------------------------------

private enum class DetailsView { CONTENT, FAILED, LOADING }

// Flathub's data is waited for when the app is there; a distro-only app shows at once, its package's data as it comes.
private fun viewOf(state: DetailsState): DetailsView {
    val isFlathubPending = state.ref.flathubId != null && state.details == null && !state.isFlathubFailed
    val isFailed = state.isFlathubFailed && state.packageName == null && !state.isDistroLoading
    return DetailsView.LOADING.takeIf { isFlathubPending } ?: DetailsView.FAILED.takeIf { isFailed } ?: DetailsView.CONTENT
}

private val DETAILS_VIEWS: Map<DetailsView, @Composable (DetailsState, StoreUi, StoreViewModel) -> Unit> = mapOf(
    DetailsView.CONTENT to { state, ui, vm -> DetailsContent(state, ui, vm) },
    DetailsView.FAILED to { state, _, vm -> Problem(R.string.store_details_failed, R.string.store_retry) { vm.openDetails(state.ref) } },
    DetailsView.LOADING to { _, _, _ -> Centered { CircularProgressIndicator() } },
)

@Composable
fun DetailsPage(state: DetailsState, ui: StoreUi, viewModel: StoreViewModel) = DETAILS_VIEWS.getValue(viewOf(state))(state, ui, viewModel)

@Composable
private fun DetailsContent(state: DetailsState, ui: StoreUi, viewModel: StoreViewModel) {
    val listState = rememberLazyListState()
    val flathub = state.details
    val distro = state.distroDetails
    val screenshots = flathub?.screenshots.orEmpty()
    val paragraphs = flathub?.description?.takeIf { it.isNotEmpty() } ?: distro?.description.orEmpty()
    LazyColumn(Modifier.fillMaxSize().desktopScroll(listState), state = listState, contentPadding = PAGE_PADDING, verticalArrangement = Arrangement.spacedBy(14.dp)) {
        item(key = "hero") { DetailsHero(state, ui, viewModel) }
        item(key = "facts") { FactTiles(state) }
        if (screenshots.isNotEmpty()) item(key = "shots") { Screenshots(screenshots) }
        item(key = "about") { AboutAndFacts(state, ui, paragraphs) }
    }
}

@Composable
private fun DetailsHero(state: DetailsState, ui: StoreUi, viewModel: StoreViewModel) {
    val colors = MaterialTheme.colorScheme
    val flathub = state.details
    val ref = state.ref.copy(packageName = state.packageName)
    val iconUrl = flathub?.iconUrl ?: ref.iconUrl
    val icon by rememberRemoteImage(iconUrl, ICON_PIXELS)
    val accent = remember(icon) { icon?.let(RemoteImages::findAccent) } ?: colors.primary
    val summary = flathub?.summary?.ifBlank { null } ?: state.distroDetails?.summary?.ifBlank { null } ?: ref.summary
    BoxWithConstraints(Modifier.fillMaxWidth()) {
        val isWide = maxWidth > 820.dp
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(28.dp)).background(colors.surfaceContainerLow)
                .drawBehind { drawRect(Brush.radialGradient(listOf(accent.copy(alpha = 0.22f), Color.Transparent), Offset.Zero, size.width * 0.6f)) }
                .padding(28.dp),
            horizontalArrangement = Arrangement.spacedBy(28.dp),
        ) {
            AppIcon(iconUrl, 112.dp, packageOf(ref, ui))
            Column(Modifier.weight(1f)) {
                NameLine(flathub?.name ?: ref.name, flathub?.isVerified == true, MaterialTheme.typography.headlineMedium.copy(fontSize = 32.sp), Modifier.padding(top = 4.dp))
                flathub?.developer?.takeIf { it.isNotBlank() }?.let { Text(it, color = colors.onSurfaceVariant) }
                Text(summary, Modifier.padding(top = 12.dp), fontSize = 16.sp)
                Row(Modifier.padding(top = 14.dp), horizontalArrangement = Arrangement.spacedBy(6.dp)) { SourceBadges(ref, ui, isLong = true) }
                if (!isWide) Column(Modifier.padding(top = 16.dp)) { ActionColumn(state, ui, viewModel) }
            }
            if (isWide) Column(Modifier.width(330.dp)) { ActionColumn(state, ui, viewModel) }
        }
    }
}

/** The main action for the chosen source (or the running task), and the Source box. */
@Composable
private fun ActionColumn(state: DetailsState, ui: StoreUi, viewModel: StoreViewModel) {
    SourceActions(state, ui, viewModel)
    SourceBox(state, ui, viewModel)
}

@Composable
private fun SourceActions(state: DetailsState, ui: StoreUi, viewModel: StoreViewModel) {
    val ref = state.ref.copy(packageName = state.packageName)
    val task = ui.task
    if (task != null && task.key == ref.key) return TaskInPlace(task, viewModel)
    val source = state.source
    val flathubApp = ref.flathubId?.let(ui.installedIds::get)
    val distroApp = ref.packageName?.let(ui.distroPackages::get)
    val isInstalled = mapOf(AppSource.FLATHUB to (flathubApp != null), AppSource.DISTRO to (distroApp != null)).getValue(source)
    val isReady = source == AppSource.DISTRO || ui.setup == Setup.Ready
    val canAct = ui.task == null && isReady && (source == AppSource.FLATHUB || ref.packageName != null)
    val canOpen = source == AppSource.FLATHUB || distroApp?.isTerminal == false
    var isRemoving by remember { mutableStateOf(false) }
    val large = Modifier.fillMaxWidth().height(44.dp)
    if (!isInstalled) {
        Button(onClick = { viewModel.install(ref, source) }, enabled = canAct, modifier = large) {
            Icon(Icons.Outlined.Download, null, Modifier.size(20.dp))
            Text(stringResource(R.string.store_action_install), Modifier.padding(start = 8.dp))
        }
    }
    if (isInstalled) {
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            if (canOpen) Button(onClick = { viewModel.open(ref, source) }, enabled = canAct, modifier = Modifier.weight(1f).height(44.dp)) { Text(stringResource(R.string.store_action_open)) }
            OutlinedButton(onClick = { isRemoving = true }, enabled = canAct, modifier = Modifier.weight(1f).height(44.dp)) { Text(stringResource(R.string.store_action_remove)) }
        }
        flathubApp?.takeIf { source == AppSource.FLATHUB && it.appId in ui.updateIds }?.let { app ->
            FilledTonalButton(onClick = { viewModel.update(ref, app.installation) }, enabled = canAct, modifier = Modifier.fillMaxWidth().padding(top = 8.dp)) {
                Text(stringResource(R.string.store_action_update))
            }
        }
    }
    if (isRemoving) {
        RemoveDialog(ref.name, onDismiss = { isRemoving = false }) {
            isRemoving = false
            viewModel.remove(ref, source)
        }
    }
}

/** The running task on its app's page: what it does, its bar, and Stop while allowed. */
@Composable
private fun TaskInPlace(task: StoreTask, viewModel: StoreViewModel) {
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            Text(stringResource(TASK_TITLES.getValue(task.kind)), Modifier.weight(1f), color = MaterialTheme.colorScheme.primary, fontWeight = FontWeight.Medium)
            task.progress?.let { Text(stringResource(R.string.store_percent, (it * 100).toInt()), style = MaterialTheme.typography.bodySmall) }
        }
        task.progress?.let { progress -> LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth()) }
            ?: LinearProgressIndicator(Modifier.fillMaxWidth())
        if (task.canCancel) OutlinedButton(onClick = viewModel::cancelTask, modifier = Modifier.fillMaxWidth()) { Text(stringResource(R.string.store_stop)) }
    }
}

private val TASK_TITLES: Map<TaskKind, Int> = mapOf(
    TaskKind.SETUP to R.string.store_working,
    TaskKind.INSTALL to R.string.store_installing,
    TaskKind.UPDATE to R.string.store_updating,
    TaskKind.UPDATE_ALL to R.string.store_updating,
    TaskKind.SYSTEM_UPDATE to R.string.store_updating,
    TaskKind.REMOVE to R.string.store_removing,
    TaskKind.OPEN to R.string.store_opening,
)

/** Each source the app has, with its version and download size; picking one sets what the buttons do. */
@Composable
private fun SourceBox(state: DetailsState, ui: StoreUi, viewModel: StoreViewModel) {
    val info = ui.distroInfo
    val options = listOfNotNull(
        AppSource.FLATHUB.takeIf { state.ref.flathubId != null && state.details != null },
        AppSource.DISTRO.takeIf { state.packageName != null && info != null && !state.isDistroLoading },
    )
    if (options.isEmpty() && !state.isDistroLoading) return
    Column(
        Modifier.padding(top = 12.dp).fillMaxWidth().clip(RoundedCornerShape(18.dp)).background(MaterialTheme.colorScheme.surface).padding(6.dp),
        verticalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        Text(
            stringResource(R.string.store_source),
            Modifier.padding(start = 10.dp, end = 10.dp, top = 6.dp, bottom = 4.dp),
            style = MaterialTheme.typography.labelMedium,
            fontWeight = FontWeight.SemiBold,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        options.forEach { source -> SourceOption(source, state, ui, isSelected = state.source == source) { viewModel.selectDetailsSource(source) } }
        info?.takeIf { state.isDistroLoading }?.let {
            Row(Modifier.padding(10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                CircularProgressIndicator(Modifier.size(16.dp), strokeWidth = 2.dp)
                Text(stringResource(R.string.store_source_looking, it.label), style = MaterialTheme.typography.bodySmall)
            }
        }
    }
}

@Composable
private fun SourceOption(source: AppSource, state: DetailsState, ui: StoreUi, isSelected: Boolean, onSelect: () -> Unit) {
    val colors = MaterialTheme.colorScheme
    val version = mapOf(AppSource.FLATHUB to state.details?.version, AppSource.DISTRO to state.distroDetails?.version).getValue(source)
    val bytes = mapOf(AppSource.FLATHUB to state.size?.downloadBytes, AppSource.DISTRO to state.distroDetails?.downloadBytes).getValue(source)
    val line = listOfNotNull(version, bytes?.let(Formats::formatBytes)).joinToString(" · ")
    Row(
        Modifier.fillMaxWidth().clip(RoundedCornerShape(12.dp)).background(colors.primary.copy(alpha = 0.10f.takeIf { isSelected } ?: 0f))
            .clickable(onClick = onSelect).padding(horizontal = 10.dp, vertical = 9.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        RadioButton(selected = isSelected, onClick = onSelect, modifier = Modifier.size(20.dp))
        SOURCE_BADGES.getValue(source)(ui)
        Spacer(Modifier.weight(1f))
        Column(horizontalAlignment = Alignment.End) {
            if (line.isNotEmpty()) Text(line, style = MaterialTheme.typography.bodySmall, color = colors.onSurfaceVariant)
            Text(stringResource(SOURCE_NOTES.getValue(source)), style = MaterialTheme.typography.bodySmall, color = colors.onSurfaceVariant)
        }
    }
}

private val SOURCE_NOTES: Map<AppSource, Int> = mapOf(
    AppSource.FLATHUB to R.string.store_source_flathub_note,
    AppSource.DISTRO to R.string.store_source_distro_note,
)

private class Fact(val icon: ImageVector, val value: String, val label: Int)

/** Download size, size on disk, the verified mark and the license, for the chosen source. */
@Composable
private fun FactTiles(state: DetailsState) {
    val isFlathub = state.source == AppSource.FLATHUB
    val download = state.size?.downloadBytes.takeIf { isFlathub } ?: state.distroDetails?.downloadBytes.takeUnless { isFlathub }
    val onDisk = state.size?.installedBytes.takeIf { isFlathub } ?: state.distroDetails?.installedBytes.takeUnless { isFlathub }
    val facts = listOfNotNull(
        download?.let { Fact(Icons.Outlined.Download, Formats.formatBytes(it), R.string.store_fact_download_size) },
        onDisk?.let { Fact(Icons.Outlined.Storage, Formats.formatBytes(it), R.string.store_fact_on_disk) },
        state.details?.takeIf { isFlathub && it.isVerified }?.let { Fact(Icons.Outlined.VerifiedUser, stringResource(R.string.store_verified), R.string.store_fact_verified) },
        state.details?.license?.takeIf { isFlathub }?.let { Fact(Icons.Outlined.Description, it, R.string.store_fact_license_label) },
    )
    if (facts.isEmpty()) return
    GridRows(facts, minCell = 180.dp, spacing = 12.dp) { fact ->
        Row(
            Modifier.fillMaxWidth().clip(RoundedCornerShape(18.dp)).background(MaterialTheme.colorScheme.surfaceContainerLow).padding(horizontal = 16.dp, vertical = 14.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            Box(Modifier.size(38.dp).clip(RoundedCornerShape(12.dp)).background(MaterialTheme.colorScheme.secondaryContainer), contentAlignment = Alignment.Center) {
                Icon(fact.icon, null, Modifier.size(20.dp), tint = MaterialTheme.colorScheme.onSecondaryContainer)
            }
            Column {
                Text(fact.value, fontWeight = FontWeight.SemiBold, maxLines = 1, overflow = TextOverflow.Ellipsis)
                Text(stringResource(fact.label), style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
}

@Composable
private fun Screenshots(urls: List<String>) {
    val rowState = rememberLazyListState()
    LazyRow(Modifier.fillMaxWidth().desktopScroll(rowState, Orientation.Horizontal), state = rowState, horizontalArrangement = Arrangement.spacedBy(14.dp)) {
        items(urls) { url -> Screenshot(url) }
    }
}

@Composable
private fun Screenshot(url: String) {
    val image by rememberRemoteImage(url, SCREENSHOT_PIXELS)
    val modifier = Modifier.size(width = 380.dp, height = 238.dp).clip(RoundedCornerShape(16.dp)).background(MaterialTheme.colorScheme.surfaceContainerLow)
    image?.let { Image(it, contentDescription = null, modifier = modifier, contentScale = ContentScale.Crop) }
        ?: Box(modifier, contentAlignment = Alignment.Center) { CircularProgressIndicator(Modifier.size(24.dp)) }
}

/** About (the first paragraphs, Show more for the rest) beside the facts: version, developer, id, where it goes, website. */
@Composable
private fun AboutAndFacts(state: DetailsState, ui: StoreUi, paragraphs: List<String>) {
    BoxWithConstraints(Modifier.fillMaxWidth().padding(top = 8.dp)) {
        val isWide = maxWidth > 820.dp
        if (isWide) {
            Row(horizontalArrangement = Arrangement.spacedBy(28.dp)) {
                Column(Modifier.weight(1f)) { About(paragraphs) }
                Column(Modifier.width(340.dp)) { FactsTable(state, ui) }
            }
        }
        if (!isWide) {
            Column(verticalArrangement = Arrangement.spacedBy(20.dp)) {
                About(paragraphs)
                FactsTable(state, ui)
            }
        }
    }
}

@Composable
private fun About(paragraphs: List<String>) {
    if (paragraphs.isEmpty()) return
    var isExpanded by remember { mutableStateOf(false) }
    Text(stringResource(R.string.store_about), Modifier.padding(bottom = 10.dp), style = MaterialTheme.typography.titleMedium.copy(fontSize = 18.sp), fontWeight = FontWeight.SemiBold)
    paragraphs.take(ABOUT_PARAGRAPHS.takeUnless { isExpanded } ?: paragraphs.size).forEach { paragraph ->
        Text(paragraph, Modifier.padding(bottom = 10.dp), style = MaterialTheme.typography.bodyLarge.copy(fontSize = 15.sp, lineHeight = 23.sp))
    }
    if (!isExpanded && paragraphs.size > ABOUT_PARAGRAPHS) {
        TextButton(onClick = { isExpanded = true }, contentPadding = PaddingValues(0.dp)) { Text(stringResource(R.string.store_show_more)) }
    }
}

@Composable
private fun FactsTable(state: DetailsState, ui: StoreUi) {
    val uriHandler = LocalUriHandler.current
    val isFlathub = state.source == AppSource.FLATHUB
    val flathub = state.details
    val distro = state.distroDetails
    val container = ui.container.orEmpty()
    val version = flathub?.version.takeIf { isFlathub } ?: distro?.version.takeUnless { isFlathub }
    val homepage = flathub?.homepage ?: distro?.homepage
    val rows = listOfNotNull(
        version?.let { R.string.store_fact_version_label to it },
        flathub?.developer?.takeIf { it.isNotBlank() }?.let { R.string.store_fact_developer to it },
        state.ref.flathubId?.takeIf { isFlathub }?.let { R.string.store_fact_app_id to it },
        state.packageName?.takeUnless { isFlathub }?.let { R.string.store_fact_package to it },
        R.string.store_fact_installs_to to stringResource(INSTALLS_TO.getValue(state.source), container),
    )
    Column(Modifier.fillMaxWidth().clip(RoundedCornerShape(20.dp)).background(MaterialTheme.colorScheme.surfaceContainerLow).padding(horizontal = 18.dp, vertical = 6.dp)) {
        rows.forEachIndexed { index, (label, value) ->
            if (index > 0) HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
            FactRow(stringResource(label)) { Text(value, maxLines = 1, overflow = TextOverflow.Ellipsis) }
        }
        homepage?.let { url ->
            HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant)
            FactRow(stringResource(R.string.store_homepage)) {
                Row(
                    Modifier.clickable { runCatching { uriHandler.openUri(url) } },
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(4.dp),
                ) {
                    Text(url.substringAfter("://").removePrefix("www.").trimEnd('/'), color = MaterialTheme.colorScheme.primary, fontWeight = FontWeight.Medium, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.weight(1f, fill = false))
                    Icon(Icons.AutoMirrored.Filled.OpenInNew, null, Modifier.size(14.dp), tint = MaterialTheme.colorScheme.primary)
                }
            }
        }
    }
}

/** Flathub installs for the person (`--user`); the distro's packages are for everyone in the container. */
private val INSTALLS_TO: Map<AppSource, Int> = mapOf(
    AppSource.FLATHUB to R.string.store_installs_to_user,
    AppSource.DISTRO to R.string.store_installs_to_all,
)

@Composable
private fun FactRow(label: String, value: @Composable () -> Unit) {
    Row(Modifier.fillMaxWidth().padding(vertical = 10.dp), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        Text(label, color = MaterialTheme.colorScheme.onSurfaceVariant)
        Box(Modifier.weight(1f), contentAlignment = Alignment.CenterEnd) { value() }
    }
}

// ---- shared -------------------------------------------------------------------------------------------------

@Composable
private fun RemoveDialog(name: String, onDismiss: () -> Unit, onConfirm: () -> Unit) {
    AlertDialog(
        onDismissRequest = onDismiss,
        title = { Text(stringResource(R.string.store_remove_title, name)) },
        text = { Text(stringResource(R.string.store_remove_text)) },
        confirmButton = { TextButton(onClick = onConfirm) { Text(stringResource(R.string.store_action_remove), color = MaterialTheme.colorScheme.error) } },
        dismissButton = { TextButton(onClick = onDismiss) { Text(stringResource(R.string.store_cancel)) } },
    )
}

@Composable
private fun Centered(content: @Composable () -> Unit) {
    Box(Modifier.fillMaxWidth().padding(24.dp), contentAlignment = Alignment.Center) { content() }
}

@Composable
private fun Problem(text: Int, action: Int? = null, onAction: () -> Unit = {}) {
    Column(Modifier.fillMaxWidth().padding(32.dp), horizontalAlignment = Alignment.CenterHorizontally, verticalArrangement = Arrangement.spacedBy(12.dp)) {
        Text(stringResource(text), style = MaterialTheme.typography.bodyLarge)
        action?.let { OutlinedButton(onClick = onAction) { Text(stringResource(it)) } }
    }
}

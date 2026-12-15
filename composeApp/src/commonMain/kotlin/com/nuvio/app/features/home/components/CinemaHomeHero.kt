package com.nuvio.app.features.home.components

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.rounded.ArrowBack
import androidx.compose.material.icons.automirrored.rounded.ArrowForward
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.nuvio.app.core.ui.AppTheme
import com.nuvio.app.core.ui.NuvioAsyncImage
import com.nuvio.app.core.ui.accentBrush
import com.nuvio.app.core.ui.appTheme
import com.nuvio.app.core.ui.themePalette
import com.nuvio.app.features.home.MetaPreview
import nuvio.composeapp.generated.resources.*
import org.jetbrains.compose.resources.stringResource

/** Desktop spotlight: one decoded backdrop, manual paging, no per-frame motion. */
@Composable
internal fun CinemaHomeHero(
    items: List<MetaPreview>,
    modifier: Modifier = Modifier,
    onItemClick: ((MetaPreview) -> Unit)?,
) {
    if (items.isEmpty()) return
    var index by remember { mutableIntStateOf(0) }
    val item = items[index.mod(items.size)]
    val colors = MaterialTheme.colorScheme
    val isChristmas = MaterialTheme.appTheme == AppTheme.CHRISTMAS
    val palette = MaterialTheme.themePalette
    val eyebrowColor = if (isChristmas) Color(0xFFFFD272) else colors.primary
    val genreColor = if (isChristmas) Color(0xFFFF8A9A) else colors.primary
    val cardBorderColor = if (isChristmas) Color(0xFFFFD272).copy(alpha = 0.38f) else colors.outline.copy(alpha = 0.34f)
    Column(modifier.fillMaxWidth().padding(horizontal = 32.dp, vertical = 28.dp)) {
        Text(stringResource(Res.string.cinema_discover), color = eyebrowColor,
            style = MaterialTheme.typography.labelSmall.copy(letterSpacing = 2.sp), fontWeight = FontWeight.Bold)
        Spacer(Modifier.height(10.dp))
        Text(stringResource(Res.string.cinema_home_title), color = colors.onBackground,
            style = MaterialTheme.typography.headlineLarge.copy(fontWeight = FontWeight.Bold, letterSpacing = (-1).sp))
        Spacer(Modifier.height(6.dp))
        Text(stringResource(Res.string.cinema_home_subtitle), color = colors.onSurfaceVariant,
            style = MaterialTheme.typography.bodyMedium)
        Spacer(Modifier.height(26.dp))
        BoxWithConstraints(Modifier.fillMaxWidth().clip(RoundedCornerShape(18.dp))
            .border(1.dp, cardBorderColor, RoundedCornerShape(18.dp))
            .background(colors.surface)) {
            val narrow = maxWidth < 800.dp
            val height = if (narrow) 410.dp else 390.dp
            Box(Modifier.fillMaxWidth().height(height)) {
                NuvioAsyncImage(model = item.banner ?: item.poster, contentDescription = null,
                    modifier = Modifier.align(Alignment.CenterEnd).fillMaxWidth(if (narrow) 1f else 0.72f).fillMaxHeight(),
                    contentScale = ContentScale.Crop)
                Box(Modifier.fillMaxSize().background(Brush.horizontalGradient(
                    0f to colors.surface, 0.28f to colors.surface.copy(alpha = 0.97f),
                    0.57f to colors.surface.copy(alpha = 0.62f), 1f to Color.Transparent)))
                Box(Modifier.fillMaxSize().background(Brush.verticalGradient(
                    listOf(Color.Transparent, Color.Black.copy(alpha = 0.28f)))))
                Box(Modifier.fillMaxSize().background(Brush.radialGradient(
                    colors = listOf(
                        colors.primary.copy(alpha = if (isChristmas) 0.14f else 0.08f),
                        Color.Transparent,
                    ),
                )))
                Box(
                    Modifier
                        .align(Alignment.TopCenter)
                        .fillMaxWidth()
                        .height(1.5.dp)
                        .background(
                            Brush.horizontalGradient(
                                if (isChristmas) {
                                    listOf(
                                        Color(0x26FFD272),
                                        Color(0xB8FFF8E4),
                                        Color(0x40D9233B),
                                    )
                                } else {
                                    listOf(
                                        Color.Transparent,
                                        Color.White.copy(alpha = 0.16f),
                                        Color.Transparent,
                                    )
                                },
                            ),
                        ),
                )
                Column(Modifier.align(Alignment.CenterStart).padding(horizontal = if (narrow) 24.dp else 32.dp, vertical = 24.dp)
                    .fillMaxWidth(if (narrow) 0.86f else 0.58f)) {
                    Row(
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        Text(stringResource(Res.string.cinema_spotlight), color = eyebrowColor,
                            style = MaterialTheme.typography.labelSmall.copy(letterSpacing = 2.sp), fontWeight = FontWeight.Bold)
                        if (isChristmas) {
                            Box(
                                modifier = Modifier
                                    .clip(RoundedCornerShape(50))
                                    .background(Color(0xFFD9233B).copy(alpha = 0.26f))
                                    .border(1.dp, Color(0xFFFFD272).copy(alpha = 0.40f), RoundedCornerShape(50))
                                    .padding(horizontal = 8.dp, vertical = 2.dp),
                            ) {
                                Text(
                                    text = stringResource(Res.string.cinema_holiday_badge),
                                    color = Color(0xFFFFD272),
                                    style = MaterialTheme.typography.labelSmall,
                                    fontWeight = FontWeight.SemiBold,
                                )
                            }
                        }
                    }
                    Spacer(Modifier.height(12.dp))
                    Text(item.name, color = colors.onSurface,
                        style = MaterialTheme.typography.displaySmall.copy(fontSize = if (narrow) 32.sp else 38.sp,
                            lineHeight = if (narrow) 36.sp else 42.sp, fontWeight = FontWeight.Bold, letterSpacing = (-1).sp),
                        maxLines = 2, overflow = TextOverflow.Ellipsis)
                    Spacer(Modifier.height(8.dp))
                    Text(item.genres.take(3).joinToString("  /  ").ifBlank { item.type.uppercase() },
                        color = genreColor, style = MaterialTheme.typography.labelMedium, maxLines = 1,
                        overflow = TextOverflow.Ellipsis)
                    item.description?.takeIf { it.isNotBlank() }?.let {
                        Spacer(Modifier.height(10.dp))
                        Text(it, color = colors.onSurfaceVariant, style = MaterialTheme.typography.bodyMedium,
                            maxLines = 2, overflow = TextOverflow.Ellipsis)
                    }
                    Spacer(Modifier.height(16.dp))
                    if (isChristmas) {
                        val buttonShape = RoundedCornerShape(8.dp)
                        Row(
                            modifier = Modifier
                                .clip(buttonShape)
                                .background(palette.accentBrush())
                                .clickable(enabled = onItemClick != null) { onItemClick?.invoke(item) }
                                .padding(horizontal = 20.dp, vertical = 13.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Text(
                                text = stringResource(Res.string.cinema_details),
                                color = palette.onSecondary,
                                style = MaterialTheme.typography.labelMedium,
                                fontWeight = FontWeight.Bold,
                            )
                            Spacer(Modifier.width(16.dp))
                            Icon(
                                imageVector = Icons.AutoMirrored.Rounded.ArrowForward,
                                contentDescription = null,
                                tint = palette.onSecondary,
                                modifier = Modifier.size(18.dp),
                            )
                        }
                    } else {
                        Button(onClick = { onItemClick?.invoke(item) }, enabled = onItemClick != null,
                            shape = RoundedCornerShape(8.dp), contentPadding = PaddingValues(horizontal = 20.dp, vertical = 13.dp)) {
                            Text(stringResource(Res.string.cinema_details), style = MaterialTheme.typography.labelMedium,
                                fontWeight = FontWeight.Bold)
                            Spacer(Modifier.width(16.dp))
                            Icon(Icons.AutoMirrored.Rounded.ArrowForward, null, Modifier.size(18.dp))
                        }
                    }
                }
                if (items.size > 1) {
                    Row(Modifier.align(Alignment.BottomEnd).padding(18.dp), verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text("${index.mod(items.size) + 1} / ${items.size}", color = Color.White,
                            style = MaterialTheme.typography.labelMedium)
                        FilledTonalIconButton(onClick = { index = (index - 1).mod(items.size) }, shape = RoundedCornerShape(8.dp)) {
                            Icon(Icons.AutoMirrored.Rounded.ArrowBack, stringResource(Res.string.cinema_previous))
                        }
                        FilledTonalIconButton(onClick = { index = (index + 1).mod(items.size) }, shape = RoundedCornerShape(8.dp)) {
                            Icon(Icons.AutoMirrored.Rounded.ArrowForward, stringResource(Res.string.cinema_next))
                        }
                    }
                }
            }
        }
    }
}

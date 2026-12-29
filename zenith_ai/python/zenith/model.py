"""ZenithNet-tiny: a small fully-convolutional network.

Input : (B, C, 512, 512) reflectance, C = number of bands in config
Output: (B, 4, 64, 64)  class scores, one cell per 8x8 pixels
Uses depthwise-separable convolutions (MobileNet style) to stay cheap on small chips.
"""
import torch
from torch import nn


def conv_bn(ci, co, k=3, s=1, groups=1, dil=1):
    return nn.Sequential(
        nn.Conv2d(ci, co, k, s, padding=dil * (k // 2), dilation=dil, groups=groups, bias=False),
        nn.BatchNorm2d(co),
        nn.ReLU(inplace=True),
    )


class DSBlock(nn.Module):
    """Depthwise 3x3 conv (one filter per channel) + pointwise 1x1 conv (mixes channels)."""

    def __init__(self, ci, co, stride=1, dil=1):
        super().__init__()
        self.dw = conv_bn(ci, ci, 3, stride, groups=ci, dil=dil)
        self.pw = conv_bn(ci, co, 1)
        self.residual = stride == 1 and ci == co

    def forward(self, x):
        y = self.pw(self.dw(x))
        return x + y if self.residual else y


class ZenithNet(nn.Module):
    def __init__(self, in_ch: int, n_classes: int = 4, width: int = 16):
        super().__init__()
        w = width
        self.body = nn.Sequential(
            conv_bn(in_ch, w, 3, 2),       # 1/2 resolution
            DSBlock(w, 2 * w, 2),          # 1/4
            DSBlock(2 * w, 2 * w),
            DSBlock(2 * w, 4 * w, 2),      # 1/8
            DSBlock(4 * w, 4 * w, dil=2),  # dilations widen the view (cloud shadows sit
            DSBlock(4 * w, 4 * w, dil=4),  # next to clouds) without extra downsampling
            DSBlock(4 * w, 4 * w, dil=8),
        )
        self.head = nn.Conv2d(4 * w, n_classes, 1)

    def forward(self, x):
        return self.head(self.body(x))


class WithSoftmax(nn.Module):
    """Wrapper used for export: outputs probabilities instead of raw scores."""

    def __init__(self, net):
        super().__init__()
        self.net = net

    def forward(self, x):
        return torch.softmax(self.net(x), dim=1)


def count_params(m: nn.Module) -> int:
    return sum(p.numel() for p in m.parameters())
